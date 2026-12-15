//--------------------------------------------------------------------------------------
// GrassTrailUpdate_CS.hlsl
// Persistent World-Space Deformation Trail Clipmap Compute Shader
// Reprojects the camera-centered 512x512 trail buffer, applies exponential spring-back
// recovery, and stamps up to 128 simultaneous GrassInteractorComponents per frame.
//--------------------------------------------------------------------------------------

struct GrassInteractorGPU
{
    float4 posAndRadius;   // xyz: interaction center in world space, w: influence radius
    float4 velAndStrength; // xyz: horizontal velocity push bias, w: bend strength
};

cbuffer GrassTrailCB : register(b0)
{
    float4 trailOriginAndSize; // x: currOriginX, y: currOriginZ, z: worldSize, w: resolution
    float4 decayParams;        // x: deltaTime, y: recoveryRate, z: pad, w: resetFlag (>0.5 clears history)
    int2   texelShift;         // Integer texel delta from previous snapped origin to current origin
    uint   interactorCount;
    uint   pad0;
};

StructuredBuffer<GrassInteractorGPU> g_interactors : register(t0);
Texture2D<float4>                    g_prevTrail   : register(t1);
RWTexture2D<float4>                  g_currTrail   : register(u0);

[numthreads(16, 16, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    int res = (int)max(1.0f, trailOriginAndSize.w);
    if ((int)dispatchThreadId.x >= res || (int)dispatchThreadId.y >= res)
    {
        return;
    }

    // Reproject previous frame's persistent trail using the quantized camera texel delta.
    float2 bendVec = float2(0.0f, 0.0f);
    float bendMag = 0.0f;
    float stampWorldY = 0.0f;

    if (decayParams.w < 0.5f)
    {
        int2 prevCoord = int2(dispatchThreadId.xy) + texelShift;
        if (prevCoord.x >= 0 && prevCoord.x < res && prevCoord.y >= 0 && prevCoord.y < res)
        {
            float4 prev = g_prevTrail[prevCoord];
            float decay = exp(-max(decayParams.y, 0.01f) * max(decayParams.x, 0.0f));
            bendVec = prev.xy * decay;
            bendMag = prev.z * decay;
            stampWorldY = prev.w;
            if (bendMag < 0.002f)
            {
                bendVec = float2(0.0f, 0.0f);
                bendMag = 0.0f;
            }
        }
    }

    float2 uv = (float2(dispatchThreadId.xy) + 0.5f) / float(res);
    float2 worldXZ = trailOriginAndSize.xy + (uv - 0.5f) * trailOriginAndSize.z;

    // Stamp all active generic GrassInteractorComponents onto this world-space texel.
    [loop]
    for (uint i = 0u; i < interactorCount; ++i)
    {
        GrassInteractorGPU actor = g_interactors[i];
        float radius = max(actor.posAndRadius.w, 0.001f);
        float2 toTexel = worldXZ - actor.posAndRadius.xz;
        float distSq = dot(toTexel, toTexel);
        if (distSq >= radius * radius)
        {
            continue;
        }

        float dist = sqrt(distSq);
        float radialFalloff = 1.0f - smoothstep(0.0f, radius, dist);
        float influence = saturate(radialFalloff * radialFalloff * actor.velAndStrength.w);
        if (influence <= 0.001f)
        {
            continue;
        }

        float2 radialDir = (dist > 0.001f) ? (toTexel / dist) : float2(1.0f, 0.0f);
        float2 pushDir = radialDir + actor.velAndStrength.xz;
        float pushLen = length(pushDir);
        pushDir = (pushLen > 0.001f) ? (pushDir / pushLen) : radialDir;

        float2 stampedVec = pushDir * influence;
        if (influence >= bendMag)
        {
            bendVec = lerp(bendVec, stampedVec, saturate(influence * 0.85f + 0.35f));
            bendMag = influence;
            stampWorldY = actor.posAndRadius.y;
        }
        else
        {
            bendVec += stampedVec * 0.25f;
        }
    }

    float vecLen = length(bendVec);
    if (vecLen > 1.0f)
    {
        bendVec /= vecLen;
    }

    g_currTrail[dispatchThreadId.xy] = float4(bendVec.x, bendVec.y, saturate(bendMag), stampWorldY);
}
