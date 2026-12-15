//--------------------------------------------------------------------------------------
// Foliage_Shadow_VS.hlsl
// Near-Range Indirect Depth-Only Shadow Caster Vertex Shader for Procedural Grass
// Evaluates the exact same Voronoi clump, shared wind field, persistent trail clipmap,
// and Cubic Bezier spine as Foliage_VS.hlsl with zero lighting or normal ALU.
//--------------------------------------------------------------------------------------

#include "Foliage_Common.hlsli"

cbuffer ShadowCastCB : register(b2)
{
    matrix shadowLightViewProj;
};

StructuredBuffer<GrassBladeInstance> g_allBlades      : register(t0);
StructuredBuffer<uint>               g_visibleIndices : register(t1);
Texture2D                            g_windNoiseTex   : register(t2);
Texture2D                            g_windFieldTex   : register(t3);
Texture2D                            g_clumpMapTex    : register(t4);
Texture2D                            g_trailTex       : register(t5);
SamplerState                         g_samplerWrap      : register(s0);
SamplerState                         g_samplerClamp     : register(s1);
SamplerState                         g_samplerPointWrap : register(s2);

float3 EvaluateShadowBezier(float3 p0, float3 p1, float3 p2, float3 p3, float t)
{
    float u = 1.0f - t;
    float uu = u * u;
    float tt = t * t;
    return (uu * u) * p0 + (3.0f * uu * t) * p1 + (3.0f * u * tt) * p2 + (tt * t) * p3;
}

float4 main(GrassVertexInput input) : SV_POSITION
{
    uint bladeIdx = g_visibleIndices[input.instanceId];
    GrassBladeInstance inst = g_allBlades[bladeIdx];

    float bladeYaw = UnpackBladeYaw(inst.packedTransform);
    float heightScale = UnpackBladeHeightScale(inst.packedTransform);
    float widthScale = UnpackBladeWidthScale(inst.packedTransform);
    float bladeLean = UnpackBladeLean(inst.packedTransform);
    float3 terrainNormal = UnpackTerrainNormal(inst.packedSurface);
    float bladeHash = UnpackBladeHash(inst.packedSurface);
    uint speciesId = UnpackBladeSpecies(inst.packedSurface);
    GrassSpeciesGPU sp = species[speciesId];

    float speciesHeightMul = max(sp.rootColorAndHeight.a, 0.05f);
    float speciesWidthMul = max(sp.midColorAndWidth.a, 0.05f);
    float speciesBendMul = max(sp.tipColorAndBend.a, 0.05f);

    float t = input.bladeCoord.y;
    float side = input.bladeCoord.x;
    float elapsedTime = cameraPosition.w;

    // Clump parameters from pre-baked Voronoi texture
    float clumpStrength = saturate(flags.w);
    float2 ownFacing2D = float2(cos(bladeYaw), sin(bladeYaw));
    float2 clumpDir = ownFacing2D;
    float clumpHeightBias = 1.0f;
    float clumpColorFactor = 0.5f;
    float2 clumpOutwardDir = ownFacing2D;

    if (clumpStrength > 0.001f)
    {
        float2 clumpUV = inst.worldPos.xz * (max(distanceFadeParams.w, 0.001f) * 0.125f);
        float4 clumpData = g_clumpMapTex.SampleLevel(g_samplerPointWrap, clumpUV, 0);
        float sc, cc, so, co;
        sincos(clumpData.r * GRASS_TWO_PI, sc, cc);
        sincos(clumpData.a * GRASS_TWO_PI, so, co);
        clumpDir = float2(cc, sc);
        clumpHeightBias = lerp(0.76f, 1.24f, clumpData.g);
        clumpColorFactor = clumpData.b;
        clumpOutwardDir = float2(co, so);
    }

    float2 blendedFacing2D = normalize(
        lerp(ownFacing2D, normalize(clumpDir * 0.72f + clumpOutwardDir * 0.28f), clumpStrength * 0.65f)
    );

    float bladeHeight = shapeParams.x * speciesHeightMul * heightScale * lerp(1.0f, clumpHeightBias, clumpStrength);
    float bladeBaseWidth = shapeParams.y * speciesWidthMul * heightScale * widthScale;

    // Sample shared engine wind field (fast single fetch for near LOD0 shadow casters)
    float windSpeed = windParams.x;
    float windStrength = windParams.y;
    float2 baseWindDir = windDirAndTerrain.xy;
    float windDirLen = length(baseWindDir);
    baseWindDir = (windDirLen > 1e-4f) ? (baseWindDir / windDirLen) : float2(1.0f, 0.0f);

    float2 windFieldVel = baseWindDir * (windStrength * 0.55f);
    float gustPulse = 0.5f;
    float localTurb = trailAndViewportParams.w;
    if (windFieldOriginAndSize.w > 0.5f && windFieldOriginAndSize.z > 1.0f)
    {
        float2 windUV = (inst.worldPos.xz - windFieldOriginAndSize.xy) / windFieldOriginAndSize.z + 0.5f;
        float4 wf = g_windFieldTex.SampleLevel(g_samplerClamp, saturate(windUV), 0);
        windFieldVel = wf.xy;
        gustPulse = wf.z;
        localTurb = wf.w;
    }

    float windVelLen = length(windFieldVel);
    float2 activeWindDir = (windVelLen > 1e-4f) ? (windFieldVel / windVelLen) : baseWindDir;

    float coherentPhase = lerp(bladeHash, clumpColorFactor, clumpStrength * 0.65f) * GRASS_TWO_PI;
    float flutterPhase = elapsedTime * (windSpeed * 3.8f + 1.4f) + coherentPhase + dot(inst.worldPos.xz, float2(0.8f, 1.1f));
    float microFlutter = sin(flutterPhase) * (0.03f + 0.08f * gustPulse + 0.05f * localTurb) * max(windStrength, windVelLen);

    // Sample persistent deformation trail clipmap so trampled grass casts trampled shadows
    float2 trampleDir = float2(0.0f, 0.0f);
    float trampleBend = 0.0f;
    if (trailAndViewportParams.y > 0.5f && trailOriginAndSize.z > 1.0f)
    {
        float2 trailRel = (inst.worldPos.xz - trailOriginAndSize.xy) / trailOriginAndSize.z;
        float maxTrailAxis = max(abs(trailRel.x), abs(trailRel.y));
        if (maxTrailAxis < 0.50f)
        {
            float4 trailData = g_trailTex.SampleLevel(g_samplerClamp, trailRel + 0.5f, 0);
            float borderFade = 1.0f - smoothstep(0.42f, 0.50f, maxTrailAxis);
            float vertFade = 1.0f - smoothstep(trailOriginAndSize.w * 0.6f, trailOriginAndSize.w, abs(inst.worldPos.y - trailData.w));
            float effectiveTrail = saturate(trailData.z) * borderFade * vertFade;
            if (effectiveTrail > 0.001f)
            {
                trampleDir = trailData.xy;
                trampleBend = effectiveTrail;
            }
        }
    }

    float restPitch = shapeParams.z * speciesBendMul * lerp(0.55f, 1.25f, bladeLean);
    float windBendAngle = (windVelLen * 0.58f + microFlutter) * speciesBendMul * lerp(0.75f, 1.20f, bladeLean);
    float2 bendVector = blendedFacing2D * restPitch + activeWindDir * windBendAngle;
    float maxPitchLimit = 1.22f;
    if (trampleBend > 0.001f)
    {
        float trampleLen = length(trampleDir);
        float2 trampleAxis = (trampleLen > 0.001f) ? (trampleDir / trampleLen) : activeWindDir;
        bendVector = lerp(bendVector, trampleAxis * 1.38f, saturate(trampleBend));
        maxPitchLimit = lerp(1.22f, 1.42f, saturate(trampleBend));
    }

    float totalBendAngle = min(length(bendVector), maxPitchLimit);
    float2 bendAxis2D = (totalBendAngle > 1e-4f) ? (bendVector / totalBendAngle) : blendedFacing2D;

    float3 upAxis = normalize(lerp(float3(0.0f, 1.0f, 0.0f), terrainNormal, 0.35f));
    float3 bendDir3D = normalize(float3(bendAxis2D.x, 0.0f, bendAxis2D.y) - upAxis * dot(float3(bendAxis2D.x, 0.0f, bendAxis2D.y), upAxis));

    float3 ownFacing3D = float3(blendedFacing2D.x, 0.0f, blendedFacing2D.y);
    float3 ownFacingProj = ownFacing3D - upAxis * dot(ownFacing3D, upAxis);
    float ownLen = length(ownFacingProj);
    ownFacing3D = (ownLen > 1e-4f) ? (ownFacingProj / ownLen) : bendDir3D;
    float3 orthoAxis = normalize(cross(upAxis, ownFacing3D));

    float bendCurve = saturate(shapeParams.w);
    float midAngle = totalBendAngle * lerp(0.24f, 0.52f, bendCurve);
    float upperAngle = totalBendAngle * lerp(0.62f, 0.86f, bendCurve);

    float3 p0 = inst.worldPos;
    float3 p1 = p0 + (upAxis * cos(midAngle * 0.45f) + bendDir3D * sin(midAngle * 0.45f)) * (bladeHeight * 0.35f);
    float3 p2 = p0 + (upAxis * cos(upperAngle) + bendDir3D * sin(upperAngle)) * (bladeHeight * 0.72f);
    float3 p3 = p0 + (upAxis * cos(totalBendAngle) + bendDir3D * sin(totalBendAngle)) * bladeHeight;

    float3 curvePos = EvaluateShadowBezier(p0, p1, p2, p3, t);
    float taperExp = (speciesId == 1u) ? 0.50f : ((speciesId == 3u) ? 0.85f : 0.65f);
    float taper = pow(saturate(1.0f - t * t), taperExp);
    float halfWidth = bladeBaseWidth * taper * 0.5f;

    float3 worldPos = curvePos + orthoAxis * (side * halfWidth);
    return mul(float4(worldPos, 1.0f), shadowLightViewProj);
}
