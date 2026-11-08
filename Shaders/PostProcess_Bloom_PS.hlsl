//--------------------------------------------------------------------------------------
// PostProcess_Bloom_PS.hlsl
// Dual-Filter 4-Mip HDR Bloom Downsample (with Soft-Knee Prefilter) & 9-Tap Tent Upsample
//--------------------------------------------------------------------------------------

Texture2D    SourceTex          : register(t0);
Texture2D    LowMipTex          : register(t1);
SamplerState LinearClampSampler : register(s0);

cbuffer cbBloom : register(b0)
{
    float2 TexelSize;
    float  Threshold;
    float  SoftKnee;
    float3 BloomTint;
    int    PassType; // 0 = Prefilter + Downsample, 1 = Mip Downsample, 2 = 9-Tap Tent Upsample
};

struct VSOutput
{
    float4 Pos      : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

float3 Prefilter(float3 color)
{
    // Clamp fireflies to prevent single-pixel NaN/Inf explosions
    color = clamp(color, 0.0f, 32.0f);
    float brightness = max(color.r, max(color.g, color.b));
    float knee = Threshold * SoftKnee + 0.0001f;
    float soft = clamp(brightness - Threshold + knee, 0.0f, 2.0f * knee);
    soft = (soft * soft) / (4.0f * knee);
    float contribution = max(soft, brightness - Threshold) / max(brightness, 0.0001f);
    return color * max(0.0f, contribution);
}

float3 SampleBox13Tap(float2 uv, float2 texel)
{
    float3 A = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2(-1.0f, -1.0f), 0).rgb;
    float3 B = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2( 0.0f, -1.0f), 0).rgb;
    float3 C = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2( 1.0f, -1.0f), 0).rgb;
    float3 D = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2(-0.5f, -0.5f), 0).rgb;
    float3 E = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2( 0.5f, -0.5f), 0).rgb;
    float3 F = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2(-1.0f,  0.0f), 0).rgb;
    float3 G = SourceTex.SampleLevel(LinearClampSampler, uv,                                0).rgb;
    float3 H = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2( 1.0f,  0.0f), 0).rgb;
    float3 I = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2(-0.5f,  0.5f), 0).rgb;
    float3 J = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2( 0.5f,  0.5f), 0).rgb;
    float3 K = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2(-1.0f,  1.0f), 0).rgb;
    float3 L = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2( 0.0f,  1.0f), 0).rgb;
    float3 M = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2( 1.0f,  1.0f), 0).rgb;

    float3 result = (D + E + I + J) * (0.5f * 0.25f);
    result += (A + B + G + F) * (0.125f * 0.25f);
    result += (B + C + H + G) * (0.125f * 0.25f);
    result += (F + G + L + K) * (0.125f * 0.25f);
    result += (G + H + M + L) * (0.125f * 0.25f);
    return result;
}

float3 SampleDualKawase5Tap(float2 uv, float2 texel)
{
    float3 center = SourceTex.SampleLevel(LinearClampSampler, uv, 0).rgb * 4.0f;
    float3 d0 = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2(-1.0f, -1.0f), 0).rgb;
    float3 d1 = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2( 1.0f, -1.0f), 0).rgb;
    float3 d2 = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2(-1.0f,  1.0f), 0).rgb;
    float3 d3 = SourceTex.SampleLevel(LinearClampSampler, uv + texel * float2( 1.0f,  1.0f), 0).rgb;
    return (center + d0 + d1 + d2 + d3) * 0.125f;
}

float3 SampleTent9Tap(Texture2D tex, float2 uv, float2 texel)
{
    float3 s0 = tex.SampleLevel(LinearClampSampler, uv + texel * float2(-1.0f, -1.0f), 0).rgb;
    float3 s1 = tex.SampleLevel(LinearClampSampler, uv + texel * float2( 0.0f, -1.0f), 0).rgb * 2.0f;
    float3 s2 = tex.SampleLevel(LinearClampSampler, uv + texel * float2( 1.0f, -1.0f), 0).rgb;
    float3 s3 = tex.SampleLevel(LinearClampSampler, uv + texel * float2(-1.0f,  0.0f), 0).rgb * 2.0f;
    float3 s4 = tex.SampleLevel(LinearClampSampler, uv,                                0).rgb * 4.0f;
    float3 s5 = tex.SampleLevel(LinearClampSampler, uv + texel * float2( 1.0f,  0.0f), 0).rgb * 2.0f;
    float3 s6 = tex.SampleLevel(LinearClampSampler, uv + texel * float2(-1.0f,  1.0f), 0).rgb;
    float3 s7 = tex.SampleLevel(LinearClampSampler, uv + texel * float2( 0.0f,  1.0f), 0).rgb * 2.0f;
    float3 s8 = tex.SampleLevel(LinearClampSampler, uv + texel * float2( 1.0f,  1.0f), 0).rgb;

    return (s0 + s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8) * (1.0f / 16.0f);
}

float4 main(VSOutput input) : SV_TARGET
{
    float2 uv = input.TexCoord;

    if (PassType == 0)
    {
        float3 down = SampleBox13Tap(uv, TexelSize);
        return float4(Prefilter(down), 1.0f);
    }
    else if (PassType == 1)
    {
        float3 down = SampleDualKawase5Tap(uv, TexelSize);
        return float4(down, 1.0f);
    }
    else
    {
        float3 highMip = SourceTex.SampleLevel(LinearClampSampler, uv, 0).rgb;
        float3 lowMip  = SampleTent9Tap(LowMipTex, uv, TexelSize);
        float scatter  = saturate(SoftKnee);
        return float4(lerp(highMip, highMip + lowMip, scatter), 1.0f);
    }
}
