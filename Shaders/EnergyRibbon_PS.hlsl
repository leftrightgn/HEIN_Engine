//--------------------------------------------------------------------------------------
// EnergyRibbon_PS.hlsl
// Symmetric HDR Energy Ribbon Pixel Shader for Tether / Beam / Link VFX
//--------------------------------------------------------------------------------------

#include "WeaponTrail_Common.hlsli"

Texture2D NoiseMap : register(t0);
SamplerState LinearWrapSampler : register(s0);

float4 main(VSOutput input) : SV_TARGET
{
    // u: 0.0 -> 1.0 along the beam; v: 0.0 -> 1.0 across the ribbon width
    float u = saturate(input.TexCoord.x);
    float v = saturate(input.TexCoord.y);

    // Distance from ribbon centerline (0 at center, 1 at outer edges)
    float edgeDist = abs(v - 0.5f) * 2.0f;
    float radialBody = pow(saturate(1.0f - edgeDist), max(0.35f, TipFalloffPower));
    float coreMask = pow(saturate(1.0f - edgeDist), max(1.5f, TipFalloffPower * 2.5f));

    // Soft longitudinal end caps so the tether blends cleanly into endpoint particles
    float endFade = smoothstep(0.0f, 0.06f, u) * smoothstep(1.0f, 0.94f, u);

    // Dual-octave scrolling plasma noise flowing from start (u=0) toward target (u=1)
    float2 noiseUV1 = float2(u * NoiseScale - Time * NoiseScrollSpeed, v * (NoiseScale * 1.4f));
    float2 noiseUV2 = float2(u * (NoiseScale * 2.1f) - Time * (NoiseScrollSpeed * 1.55f), v * (NoiseScale * 2.8f) + 0.41f);
    float n1 = NoiseMap.Sample(LinearWrapSampler, noiseUV1).r;
    float n2 = NoiseMap.Sample(LinearWrapSampler, noiseUV2).r;
    float combinedNoise = saturate(n1 * 0.6f + n2 * 0.4f);

    // Modulate outer edge energy without breaking the hot inner core
    float plasmaMask = lerp(1.0f, smoothstep(0.18f, 0.92f, combinedNoise + coreMask * 0.5f), saturate(ErosionStrength));

    float3 finalRGB = lerp(EdgeColor.rgb, CoreColor.rgb, coreMask);
    finalRGB *= EmissiveIntensity * input.Color.rgb;

    float baseAlpha = lerp(EdgeColor.a, CoreColor.a, coreMask);
    float finalAlpha = baseAlpha * radialBody * endFade * plasmaMask * input.Color.a;

    if (finalAlpha < 0.004f)
    {
        discard;
    }

    return float4(finalRGB * finalAlpha, finalAlpha);
}

float4 PSMain(VSOutput input) : SV_TARGET
{
    return main(input);
}
