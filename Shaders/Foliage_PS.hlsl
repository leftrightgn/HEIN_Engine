//--------------------------------------------------------------------------------------
// Foliage_PS.hlsl
// Multi-Species Opaque Early-Z Procedural Grass Pixel Shader
//--------------------------------------------------------------------------------------

#include "Foliage_Common.hlsli"

Texture2D              g_colorMapTexture : register(t0);
Texture2D              g_terrainDiffuse1 : register(t1);
Texture2D              g_terrainDiffuse2 : register(t2);
Texture2D              g_terrainAlpha    : register(t3);
Texture2D              g_shadowMap       : register(t4);
SamplerState           g_samplerClamp    : register(s0);
SamplerComparisonState g_shadowSampler   : register(s1);
SamplerState           g_samplerWrap     : register(s2);

// Opaque solid procedural blade geometry with zero clip() enables full hardware Early-Z rejection.
[earlydepthstencil]
float4 main(FoliagePixelInput input) : SV_Target
{
    float heightT = saturate(input.bladeFactors.x);
    float clumpColorFactor = input.bladeFactors.y;
    float bladeHash = input.bladeFactors.z;
    float windGustFactor = input.bladeFactors.w;

    GrassSpeciesGPU sp = species[input.speciesId & 0x3u];

    // ------------------------------------------------------------------
    // PER-SPECIES 3-STOP PAINTERLY ALBEDO + CLUMP HUE SHIFT + TERRAIN BLEND
    // ------------------------------------------------------------------
    float3 lowerGrad = lerp(sp.rootColorAndHeight.rgb, sp.midColorAndWidth.rgb, smoothstep(0.0f, 0.55f, heightT));
    float3 bladeAlbedo = lerp(lowerGrad, sp.tipColorAndBend.rgb, smoothstep(0.45f, 1.0f, heightT));

    // Distance shading mip-filter factor matching Foliage_VS.hlsl to calm far-range stippling and noise.
    float farFilterStart = max(8.0f, clumpAndTipParams.y);
    float farFilterEnd = max(farFilterStart + 10.0f, min(terrainOriginAndLod.w * 0.70f, farFilterStart * 4.0f));
    float farT = smoothstep(farFilterStart, farFilterEnd, input.viewZ);

    // Subtle clump-level painterly color modulation plus gentle per-blade micro luminance variation (faded out at distance).
    float clumpTintWeight = clumpAndTipParams.x * smoothstep(0.15f, 0.95f, heightT) * clumpColorFactor * (1.0f - farT);
    bladeAlbedo = lerp(bladeAlbedo, bladeAlbedo * sp.accentAndSss.rgb * 1.35f, saturate(clumpTintWeight));
    bladeAlbedo *= lerp(lerp(0.90f, 1.10f, bladeHash), 1.0f, farT);

    // Procedural albedo mipmapping: converge per-species and root-to-tip contrast toward a coherent average meadow tone at distance.
    float3 farMeadowAlbedo = species[0].midColorAndWidth.rgb * 0.55f
                           + species[2].midColorAndWidth.rgb * 0.25f
                           + species[3].midColorAndWidth.rgb * 0.20f;
    bladeAlbedo = lerp(bladeAlbedo, farMeadowAlbedo, farT * 0.85f);

    // Blend with underlying terrain color map and live terrain splat textures for seamless root-to-ground integration.
    if (windDirAndTerrain.z > 0.0f && windDirAndTerrain.w > 0.0f)
    {
        float2 terrainUV = saturate(float2(
            (input.worldPos.x - terrainOriginAndLod.x) / windDirAndTerrain.z + 0.5f,
            (input.worldPos.z - terrainOriginAndLod.z) / windDirAndTerrain.w + 0.5f
        ));

        if (flags.x > 0.5f)
        {
            float3 terrainColor = g_colorMapTexture.Sample(g_samplerClamp, terrainUV).rgb;
            float tipPreserve = (input.speciesId == 1u) ? 0.12f : 0.35f;
            float farTipPreserve = lerp(tipPreserve, 1.0f, farT);
            float rootColorMapWeight = saturate(flags.y) * lerp(1.0f, farTipPreserve, heightT);
            bladeAlbedo = lerp(bladeAlbedo, bladeAlbedo * terrainColor * 1.45f, rootColorMapWeight);
        }

        // Terrain splat albedo parity: sample TerrainComponent's diffuse/secondary/alpha splat textures (matching V-flip).
        if (terrainSplatParams.x > 0.5f && terrainSplatParams.w > 0.001f)
        {
            float2 splatUV = float2(terrainUV.x, 1.0f - terrainUV.y);
            float2 tiledUV = splatUV * max(terrainSplatParams.z, 0.01f);
            float3 groundAlbedo = g_terrainDiffuse1.Sample(g_samplerWrap, tiledUV).rgb;
            if (terrainSplatParams.y > 0.5f)
            {
                float splatAlpha = g_terrainAlpha.Sample(g_samplerClamp, splatUV).r;
                float3 tex2Albedo = g_terrainDiffuse2.Sample(g_samplerWrap, tiledUV).rgb;
                groundAlbedo = lerp(groundAlbedo, tex2Albedo, splatAlpha);
            }
            float rootWeight = pow(1.0f - heightT, 2.0f);
            float farGroundWeight = farT * ((input.speciesId == 1u) ? 0.30f : 0.55f);
            float splatBlend = saturate(terrainSplatParams.w * max(rootWeight, farGroundWeight));
            bladeAlbedo = lerp(bladeAlbedo, groundAlbedo, splatBlend);
        }
    }

    // ------------------------------------------------------------------
    // ROOT-TO-TIP AMBIENT OCCLUSION (Flattens at distance to prevent root/tip pixel strobing)
    // ------------------------------------------------------------------
    float aoDarkness = saturate(lightColor.a);
    float aoPower = max(ambientColor.a, 0.25f);
    float rootAO = lerp(aoDarkness, 1.0f, pow(heightT, aoPower));
    rootAO = lerp(rootAO, 0.94f, farT * 0.90f);

    // ------------------------------------------------------------------
    // DIRECTIONAL SHADOW MAP (Hardware PCF with Frustum Border Feathering)
    // ------------------------------------------------------------------
    float shadow = 1.0f;
    if (flags.z > 0.5f)
    {
        float3 shadowCoords = input.shadowPos.xyz / input.shadowPos.w;
        if (shadowCoords.x >= -1.0f && shadowCoords.x <= 1.0f &&
            shadowCoords.y >= -1.0f && shadowCoords.y <= 1.0f &&
            shadowCoords.z >= 0.0f  && shadowCoords.z <= 1.0f)
        {
            float2 shadowUV;
            shadowUV.x = shadowCoords.x * 0.5f + 0.5f;
            shadowUV.y = -shadowCoords.y * 0.5f + 0.5f;

            float currentDepth = shadowCoords.z - 0.0018f;
            float shadowPercent = g_shadowMap.SampleCmpLevelZero(g_shadowSampler, shadowUV, currentDepth);
            float sampledShadow = lerp(saturate(fogParams.z), 1.0f, shadowPercent);

            float edgeDistX = 1.0f - abs(shadowCoords.x);
            float edgeDistY = 1.0f - abs(shadowCoords.y);
            float edgeDistZ = min(shadowCoords.z, 1.0f - shadowCoords.z);
            float minEdge = min(min(edgeDistX, edgeDistY), edgeDistZ);
            float edgeFactor = saturate(minEdge / 0.20f);
            shadow = lerp(1.0f, sampledShadow, edgeFactor);
        }
    }

    // ------------------------------------------------------------------
    // PAINTERLY LIGHTING: WRAPPED DIFFUSE + SH2 INDIRECT + SSS + SHEEN
    // ------------------------------------------------------------------
    float3 N = normalize(input.normal);
    float3 L = normalize(-lightDirection.xyz);
    float3 V = normalize(cameraPosition.xyz - input.worldPos);
    float3 T = normalize(input.tangent);

    float NdotL = dot(N, L);
    float wrappedDiffuse = saturate((NdotL + 0.45f) / 1.45f);

    float3 shIrradiance = EvaluateGrassSH2Irradiance(N);
    float3 indirectLight = max(shIrradiance, ambientColor.rgb * 0.45f);

    float3 directLight = lightColor.rgb * wrappedDiffuse * shadow;
    float3 litColor = bladeAlbedo * (indirectLight + directLight) * rootAO;

    // View-dependent Subsurface Scattering (attenuated at distance to prevent 1-pixel tip sparkles).
    float viewBacklight = pow(saturate(dot(V, -L)), 3.0f);
    float sunGrazing = saturate(0.40f + 0.60f * max(0.0f, L.y + 0.25f));
    float sssMask = (viewBacklight * 0.75f + saturate(-NdotL) * 0.25f) * pow(heightT, 1.25f) * sunGrazing * (1.0f - farT);
    float sssIntensity = sssColorAndPower.a * sp.accentAndSss.a;
    litColor += bladeAlbedo * sssColorAndPower.rgb * lightColor.rgb * (sssMask * sssIntensity * shadow);

    // Broad sunlit Wind-Wave Sheen gliding across rolling gust crests (calmed at distance to prevent specular aliasing).
    float3 H = normalize(L + V);
    float NdotH = saturate(dot(N, H));
    float TdotH = dot(T, H);
    float anisoSheen = sqrt(saturate(1.0f - TdotH * TdotH));
    float specWave = pow(saturate(lerp(NdotH, anisoSheen, 0.40f)), 7.0f);
    float gustHighlight = lerp(0.35f, 1.45f, windGustFactor);
    float sheenAmount = specWave * smoothstep(0.25f, 1.0f, heightT) * gustHighlight * specularColorAndPower.a * lerp(1.0f, 0.12f, farT) * shadow;
    litColor += specularColorAndPower.rgb * lightColor.rgb * sheenAmount;

    // ------------------------------------------------------------------
    // FORWARD POINT LIGHTS (Parity with Terrain_PS.hlsl)
    // ------------------------------------------------------------------
    [branch]
    if (pointLightCount > 0)
    {
        [unroll]
        for (int ptIdx = 0; ptIdx < MAX_GRASS_POINT_LIGHTS; ++ptIdx)
        {
            if (ptIdx >= pointLightCount) break;

            float3 toPtLight = pointLights[ptIdx].Position - input.worldPos;
            float ptDistSq = dot(toPtLight, toPtLight);
            float ptRange = pointLights[ptIdx].Range;
            float ptRangeSq = ptRange * ptRange;
            if (ptDistSq >= ptRangeSq || ptRangeSq <= 0.0001f) continue;

            float ptDist = sqrt(ptDistSq);
            float ptAtten = 1.0f - (ptDist / ptRange);
            ptAtten *= ptAtten;

            float3 ptL = toPtLight / max(ptDist, 0.0001f);
            float ptDiff = saturate((dot(N, ptL) + 0.40f) / 1.40f);
            float3 ptColor = pointLights[ptIdx].ColorAndIntensity.rgb;
            float ptIntensity = pointLights[ptIdx].ColorAndIntensity.a;

            litColor += bladeAlbedo * ptColor * (ptDiff * ptIntensity * ptAtten * rootAO);
        }
    }

    // ------------------------------------------------------------------
    // ATMOSPHERIC FOG (Seamless horizon blend matching Terrain_PS.hlsl)
    // ------------------------------------------------------------------
    float fogFactor = saturate((input.viewZ - fogParams.x) / max(0.001f, fogParams.y - fogParams.x));
    litColor = lerp(litColor, fogColor.rgb, fogFactor);

    return float4(litColor, 1.0f);
}
