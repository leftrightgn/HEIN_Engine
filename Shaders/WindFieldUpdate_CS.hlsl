//--------------------------------------------------------------------------------------
// WindFieldUpdate_CS.hlsl
// Shared World-Space 2D Wind Vector Field Compute Shader
// Evaluates dual-octave sweeping ambient gusts plus localized WindZone volumes and
// transient combat/physics impulses into a camera-centered world-locked R16G16B16A16F map.
//--------------------------------------------------------------------------------------

struct WindImpulseGPU
{
    float4 posAndRadius;   // xyz: world center, w: influence radius
    float4 dirAndStrength; // xz: directional push, y: radialWeight (0=dir, 1=radial), w: live strength
};

cbuffer WindFieldCB : register(b0)
{
    float4 fieldOriginAndSize; // x: originX, y: originZ, z: worldSize, w: elapsedTime
    float4 windParams;         // x: windSpeed, y: windStrength, z: noiseScale, w: gustStrength
    float4 windDirAndTurb;     // xy: normalized global windDirXZ, z: turbulence, w: fieldResolution
    uint   impulseCount;
    uint3  pad0;
};

Texture2D                       g_baseNoiseTex : register(t0);
StructuredBuffer<WindImpulseGPU> g_impulses    : register(t1);
SamplerState                    g_samplerWrap  : register(s0);
RWTexture2D<float4>             g_windFieldOut : register(u0);

[numthreads(16, 16, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint res = (uint)max(1.0f, windDirAndTurb.w);
    if (dispatchThreadId.x >= res || dispatchThreadId.y >= res)
    {
        return;
    }

    // Reconstruct exact world-space XZ coordinate at the center of this snapped wind-field texel.
    float2 uv = (float2(dispatchThreadId.xy) + 0.5f) / float(res);
    float2 worldXZ = fieldOriginAndSize.xy + (uv - 0.5f) * fieldOriginAndSize.z;

    float elapsedTime = fieldOriginAndSize.w;
    float windSpeed = windParams.x;
    float windStrength = windParams.y;
    float noiseScale = windParams.z;
    float gustStrength = windParams.w;
    float turbulence = windDirAndTurb.z;

    float2 baseWindDir = windDirAndTurb.xy;
    float dirLen = length(baseWindDir);
    baseWindDir = (dirLen > 1e-4f) ? (baseWindDir / dirLen) : float2(1.0f, 0.0f);
    float2 windPerp = float2(-baseWindDir.y, baseWindDir.x);

    // Primary sweeping macro gust wave aligned with the prevailing wind direction.
    float2 macroUV = float2(
        dot(worldXZ, baseWindDir) * (noiseScale * 0.85f) - elapsedTime * windSpeed * 0.12f,
        dot(worldXZ, windPerp) * (noiseScale * 0.40f) - elapsedTime * windSpeed * 0.025f
    );
    float4 macroNoise = g_baseNoiseTex.SampleLevel(g_samplerWrap, macroUV, 0);

    // Secondary swirling detail octave breaks up periodic wave fronts across hills.
    float2 detailUV = worldXZ * (noiseScale * 2.1f) - baseWindDir * (elapsedTime * windSpeed * 0.20f);
    float4 detailNoise = g_baseNoiseTex.SampleLevel(g_samplerWrap, detailUV, 0);

    float macroWave = smoothstep(0.15f, 0.90f, macroNoise.r);
    float gustPulse = saturate(macroWave * (0.55f + 0.45f * gustStrength) + detailNoise.g * 0.22f);

    float swirlAngle = (macroNoise.g * 2.0f - 1.0f) * 0.45f + (detailNoise.r * 2.0f - 1.0f) * 0.18f;
    float sinSwirl, cosSwirl;
    sincos(swirlAngle, sinSwirl, cosSwirl);
    float2 activeDir = float2(
        baseWindDir.x * cosSwirl - baseWindDir.y * sinSwirl,
        baseWindDir.x * sinSwirl + baseWindDir.y * cosSwirl
    );

    float2 totalWindVel = activeDir * (gustPulse * windStrength);
    float totalGust = gustPulse;
    float totalTurb = saturate(turbulence * (0.35f + 0.65f * detailNoise.b) * (0.4f + 0.6f * gustPulse));

    // Accumulate localized WindZoneComponent volumes and transient radial/directional combat impulses.
    [loop]
    for (uint i = 0u; i < impulseCount; ++i)
    {
        WindImpulseGPU imp = g_impulses[i];
        float radius = max(imp.posAndRadius.w, 0.001f);
        float2 offset = worldXZ - imp.posAndRadius.xz;
        float distSq = dot(offset, offset);
        if (distSq >= radius * radius)
        {
            continue;
        }

        float dist = sqrt(distSq);
        float falloff = 1.0f - smoothstep(0.0f, radius, dist);
        falloff *= falloff;

        float2 radialDir = (dist > 0.001f) ? (offset / dist) : activeDir;
        float2 impulseDir = normalize(lerp(imp.dirAndStrength.xz, radialDir, saturate(imp.dirAndStrength.y)) + float2(1e-5f, 0.0f));
        float impulseAmp = imp.dirAndStrength.w * falloff;

        totalWindVel += impulseDir * impulseAmp;
        totalGust = saturate(totalGust + impulseAmp * 0.65f);
        totalTurb = saturate(totalTurb + impulseAmp * 0.50f);
    }

    g_windFieldOut[dispatchThreadId.xy] = float4(totalWindVel.x, totalWindVel.y, totalGust, totalTurb);
}
