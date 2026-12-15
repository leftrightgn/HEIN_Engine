//--------------------------------------------------------------------------------------
// GrassCull_CS.hlsl
// Chunk-Aware GPU Compute Frustum, Distance, Deterministic Thinning, and 3-Tier LOD Culling
// Dispatched only over visible GrassChunks so off-screen chunks cost zero GPU threads.
//--------------------------------------------------------------------------------------

struct GrassBladeInstance
{
    float3 worldPos;
    uint   packedTransform;
    uint   packedSurface;
};

cbuffer GrassCullBuffer : register(b0)
{
    float4 frustumPlanes[6];
    float4 cameraPosAndMaxDist; // xyz: culling camera world pos, w: maxRenderDistance
    float4 lodAndThinParams;    // x: lod0Dist, y: lod1Dist, z: thinStartDist, w: minFarDensity
    float4 cullRadiusAndPad;    // x: cullBoundingRadius, yzw: reserved
    uint   chunkStartIndex;
    uint   chunkBladeCount;
    uint   enableFrustumCulling;
    uint   pad0;
};

StructuredBuffer<GrassBladeInstance> g_allBlades   : register(t0);
AppendStructuredBuffer<uint>         g_lod0Indices : register(u0);
AppendStructuredBuffer<uint>         g_lod1Indices : register(u1);
AppendStructuredBuffer<uint>         g_lod2Indices : register(u2);

[numthreads(64, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint localIdx = dispatchThreadId.x;
    if (localIdx >= chunkBladeCount)
    {
        return;
    }

    uint bladeIdx = chunkStartIndex + localIdx;
    GrassBladeInstance blade = g_allBlades[bladeIdx];
    float cullRadius = cullRadiusAndPad.x;

    // Offset sphere center vertically so tall pampas/meadow blades stay inside the frustum near borders.
    float3 sphereCenter = blade.worldPos + float3(0.0f, cullRadius * 0.45f, 0.0f);

    // Distance rejection before frustum plane tests saves ALU on far blades.
    float3 delta = sphereCenter - cameraPosAndMaxDist.xyz;
    float distSq = dot(delta, delta);
    float maxDist = cameraPosAndMaxDist.w;
    if (distSq > maxDist * maxDist)
    {
        return;
    }

    // World-space 6-plane frustum sphere test (matches Gribb-Hartmann planes in ActorManager).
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

    // Deterministic far-range density thinning prevents subpixel triangle overdraw without temporal flickering.
    float thinStart = lodAndThinParams.z;
    if (dist > thinStart)
    {
        float thinRange = max(1.0f, maxDist - thinStart);
        float thinT = saturate((dist - thinStart) / thinRange);
        float keepProbability = lerp(1.0f, lodAndThinParams.w, thinT * thinT);
        float bladeHash = float((blade.packedSurface >> 20u) & 0x3FFu) / 1023.0f;
        if (bladeHash > keepProbability)
        {
            return;
        }
    }

    // Route surviving blade index into 3-tier indirect draw lists (LOD0: 5-seg, LOD1: 3-seg, LOD2: 1-seg).
    if (dist < lodAndThinParams.x)
    {
        g_lod0Indices.Append(bladeIdx);
    }
    else if (dist < lodAndThinParams.y)
    {
        g_lod1Indices.Append(bladeIdx);
    }
    else
    {
        g_lod2Indices.Append(bladeIdx);
    }
}
