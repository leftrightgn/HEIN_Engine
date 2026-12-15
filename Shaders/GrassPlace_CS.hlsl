//--------------------------------------------------------------------------------------
// GrassPlace_CS.hlsl
// GPU-Procedural World-Space Tile Grass Placement & 3-Tier LOD Routing Compute Shader
// Places world-locked jittered blades directly from TerrainComponent's GPU Height+Normal
// and Alpha Splatmap SRVs with zero CPU/disk .bin storage.
//--------------------------------------------------------------------------------------

static const float PLACE_TWO_PI = 6.28318530718f;

struct GrassBladeInstance
{
    float3 worldPos;
    uint   packedTransform;
    uint   packedSurface;
};

cbuffer GrassPlaceCB : register(b0)
{
    matrix terrainWorld;
    matrix invTerrainWorld;
    float4 frustumPlanes[6];
    float4 cameraPosAndMaxDist;   // xyz: cull camera world pos, w: maxRenderDistance
    float4 lodAndThinParams;      // x: lod0Dist, y: lod1Dist, z: thinStartDist, w: minFarDensity
    float4 terrainDimsAndRules;   // x: terrainWidth, y: terrainHeight, z: minNormalY, w: roadExclusionThreshold
    float4 scaleAndCullParams;    // x: minHeightScale, y: maxHeightScale, z: cullBoundingRadius, w: hasAlphaMap
    float4 tileOriginAndSpacing;  // x: tileOriginX, y: tileOriginZ, z: cellSpacing, w: tileGridDim
    int2   tileCellOffset;        // World-locked integer cell origin for this tile
    uint   maxProceduralBlades;
    uint   enableFrustumCulling;
};

Texture2D<float4>                      g_terrainHeightNormal : register(t0);
Texture2D<float4>                      g_terrainAlpha        : register(t1);
SamplerState                           g_samplerClamp        : register(s0);

RWStructuredBuffer<GrassBladeInstance> g_proceduralBlades    : register(u0);
RWByteAddressBuffer                    g_bladeCounter        : register(u1);
AppendStructuredBuffer<uint>           g_lod0Indices         : register(u2);
AppendStructuredBuffer<uint>           g_lod1Indices         : register(u3);
AppendStructuredBuffer<uint>           g_lod2Indices         : register(u4);

float2 Hash22(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * float3(0.1031f, 0.1030f, 0.0973f));
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.xx + p3.yz) * p3.zy);
}

float Hash12(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031f);
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.x + p3.y) * p3.z);
}

uint PickProceduralSpecies(float2 worldXZ, float randVal)
{
    float macroBiome = 0.5f + 0.5f * sin(worldXZ.x * 0.014f + sin(worldXZ.y * 0.011f) * 2.4f);
    float microPatch = 0.5f + 0.5f * cos(worldXZ.y * 0.022f - worldXZ.x * 0.017f);
    uint species = 0u; // Meadow Grass
    if (macroBiome > 0.68f && randVal < 0.42f)
    {
        species = 1u; // Tall Pampas Reed
    }
    else if (microPatch > 0.62f && randVal < 0.55f)
    {
        species = 2u; // Golden Wild
    }
    else if (randVal > 0.78f)
    {
        species = 3u; // Low Groundcover
    }
    return species;
}

GrassBladeInstance PackBladeGPU(
    float3 worldPos,
    float yawRadians,
    float heightScale,
    float widthScale,
    float lean,
    float3 terrainNormal,
    float bladeHash,
    uint speciesId)
{
    float wrappedYaw = frac(yawRadians / PLACE_TWO_PI) * PLACE_TWO_PI;
    uint qYaw = (uint)(saturate(wrappedYaw / PLACE_TWO_PI) * 4095.0f + 0.5f) & 0xFFFu;
    uint qHeight = (uint)(saturate((heightScale - 0.25f) / 2.75f) * 255.0f + 0.5f) & 0xFFu;
    uint qWidth = (uint)(saturate((widthScale - 0.40f) / 1.60f) * 63.0f + 0.5f) & 0x3Fu;
    uint qLean = (uint)(saturate(lean) * 63.0f + 0.5f) & 0x3Fu;

    float3 n = normalize(terrainNormal);
    if (n.y < 0.0f) n = -n;
    uint qNx = (uint)(saturate(n.x * 0.5f + 0.5f) * 1023.0f + 0.5f) & 0x3FFu;
    uint qNz = (uint)(saturate(n.z * 0.5f + 0.5f) * 1023.0f + 0.5f) & 0x3FFu;
    uint qHash = (uint)(saturate(bladeHash) * 1023.0f + 0.5f) & 0x3FFu;
    uint qSpecies = speciesId & 0x3u;

    GrassBladeInstance inst;
    inst.worldPos = worldPos;
    inst.packedTransform = qYaw | (qHeight << 12u) | (qWidth << 20u) | (qLean << 26u);
    inst.packedSurface = qNx | (qNz << 10u) | (qHash << 20u) | (qSpecies << 30u);
    return inst;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint gridDim = (uint)max(1.0f, tileOriginAndSpacing.w);
    if (dispatchThreadId.x >= gridDim || dispatchThreadId.y >= gridDim)
    {
        return;
    }

    // World-locked integer cell coordinate guarantees jittered blades never swim as the camera moves.
    int2 worldCell = tileCellOffset + int2(dispatchThreadId.xy);
    float2 cellF = float2(worldCell);
    float2 jitter = Hash22(cellF * 0.731f + float2(13.7f, 29.3f));
    float2 worldXZ = tileOriginAndSpacing.xy + (float2(dispatchThreadId.xy) + jitter) * tileOriginAndSpacing.z;

    // Transform candidate world XZ into terrain local space to sample exact height, normal, and road splat.
    float3 localQuery = mul(float4(worldXZ.x, 0.0f, worldXZ.y, 1.0f), invTerrainWorld).xyz;
    float terW = terrainDimsAndRules.x;
    float terH = terrainDimsAndRules.y;
    float gridX = localQuery.x + terW * 0.5f;
    float gridZ = localQuery.z + terH * 0.5f;
    if (gridX < 0.0f || gridZ < 0.0f || gridX >= (terW - 1.001f) || gridZ >= (terH - 1.001f))
    {
        return;
    }

    // Texel-centered UV aligns hardware bilinear height interpolation exactly with TerrainComponent vertices.
    float2 hnUV = float2((gridX + 0.5f) / terW, (gridZ + 0.5f) / terH);
    float4 hn = g_terrainHeightNormal.SampleLevel(g_samplerClamp, hnUV, 0);

    float3 localPos = float3(localQuery.x, hn.r, localQuery.z);
    float3 worldPos = mul(float4(localPos, 1.0f), terrainWorld).xyz;
    float3 worldNormal = normalize(mul(hn.gba, (float3x3)terrainWorld));
    if (worldNormal.y < 0.0f) worldNormal = -worldNormal;

    // Slope rejection prevents grass growing on sheer cliffs.
    if (worldNormal.y < terrainDimsAndRules.z)
    {
        return;
    }

    // Optional terrain alpha splat exclusion keeps grass off painted dirt paths and roads (matching V-flip).
    if (scaleAndCullParams.w > 0.5f && terrainDimsAndRules.w < 0.999f)
    {
        float2 alphaUV = float2(gridX / max(1.0f, terW - 1.0f), 1.0f - (gridZ / max(1.0f, terH - 1.0f)));
        float roadMask = g_terrainAlpha.SampleLevel(g_samplerClamp, alphaUV, 0).r;
        if (roadMask > terrainDimsAndRules.w)
        {
            return;
        }
    }

    // Distance & 6-plane frustum sphere test before atomic allocation saves buffer space and ALU.
    float cullRadius = scaleAndCullParams.z;
    float3 sphereCenter = worldPos + float3(0.0f, cullRadius * 0.45f, 0.0f);
    float3 delta = sphereCenter - cameraPosAndMaxDist.xyz;
    float distSq = dot(delta, delta);
    float maxDist = cameraPosAndMaxDist.w;
    if (distSq > maxDist * maxDist)
    {
        return;
    }

    if (enableFrustumCulling != 0u)
    {
        [unroll]
        for (int i = 0; i < 6; ++i)
        {
            float signedDist = dot(frustumPlanes[i].xyz, sphereCenter) + frustumPlanes[i].w;
            if (signedDist < -cullRadius)
            {
                return;
            }
        }
    }

    float dist = sqrt(distSq);
    float bladeHash = Hash12(cellF * 1.371f + float2(71.1f, 19.7f));

    // Deterministic far-range thinning matched to Foliage_VS.hlsl sink-out transition.
    float thinStart = lodAndThinParams.z;
    if (dist > thinStart)
    {
        float thinRange = max(1.0f, maxDist - thinStart);
        float thinT = saturate((dist - thinStart) / thinRange);
        float keepProbability = lerp(1.0f, lodAndThinParams.w, thinT * thinT);
        if (bladeHash > keepProbability)
        {
            return;
        }
    }

    // Reserve a slot in the fixed-capacity GPU blade pool.
    uint outIdx = 0u;
    g_bladeCounter.InterlockedAdd(0u, 1u, outIdx);
    if (outIdx >= maxProceduralBlades)
    {
        return;
    }

    float2 rndA = Hash22(cellF * 2.173f + float2(41.3f, 83.9f));
    float2 rndB = Hash22(cellF * 3.419f + float2(97.1f, 11.3f));

    float yaw = rndA.x * PLACE_TWO_PI;
    float heightScale = lerp(scaleAndCullParams.x, scaleAndCullParams.y, rndA.y);
    float widthScale = lerp(0.82f, 1.24f, rndB.x);
    float lean = lerp(0.20f, 0.85f, rndB.y);
    uint speciesId = PickProceduralSpecies(worldXZ, Hash12(cellF * 0.517f + float2(5.3f, 67.1f)));

    g_proceduralBlades[outIdx] = PackBladeGPU(worldPos, yaw, heightScale, widthScale, lean, worldNormal, bladeHash, speciesId);

    // Route index directly into 3-tier LOD indirect draw buffers (LOD0: 5-seg, LOD1: 3-seg, LOD2: 1-seg).
    if (dist < lodAndThinParams.x)
    {
        g_lod0Indices.Append(outIdx);
    }
    else if (dist < lodAndThinParams.y)
    {
        g_lod1Indices.Append(outIdx);
    }
    else
    {
        g_lod2Indices.Append(outIdx);
    }
}
