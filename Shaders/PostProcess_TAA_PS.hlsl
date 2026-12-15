//--------------------------------------------------------------------------------------
// PostProcess_TAA_PS.hlsl
// Depth-Reprojected Temporal Anti-Aliasing (TAA) Resolve Pixel Shader
// Stabilizes thin geometric grass blades and specular edges in linear HDR space using
// frontmost-depth velocity reprojection and 3x3 tone-weighted YCoCg variance clipping.
//--------------------------------------------------------------------------------------

struct VSOutput
{
    float4 Pos      : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

cbuffer CB_TAAPass : register(b0)
{
    matrix InvCurrViewProj; // Unjittered inverse (View * Proj) for world reconstruction
    matrix PrevViewProj;    // Unjittered previous-frame (View * Proj) for reprojection
    float4 TexelAndParams;  // x: 1/W, y: 1/H, z: historyBlendFactor, w: varianceClampGamma
    float4 FlagsAndPad;     // x: historyValid (0 or 1), yzw: reserved
};

Texture2D    g_currentHDR  : register(t0);
Texture2D    g_historyHDR  : register(t1);
Texture2D    g_depthTex    : register(t2);
SamplerState g_linearClamp : register(s0);
SamplerState g_pointClamp  : register(s1);

float MaxChannel(float3 c)
{
    return max(c.r, max(c.g, c.b));
}

float3 ToneWeight(float3 c)
{
    return c / (1.0f + max(0.0f, MaxChannel(c)));
}

float3 InverseToneWeight(float3 c)
{
    float3 clamped = max(0.0f, c);
    return clamped / max(1.0f - MaxChannel(clamped), 1e-3f);
}

float3 RGBToYCoCg(float3 rgb)
{
    float Y  =  0.25f * rgb.r + 0.50f * rgb.g + 0.25f * rgb.b;
    float Co =  0.50f * rgb.r                 - 0.50f * rgb.b;
    float Cg = -0.25f * rgb.r + 0.50f * rgb.g - 0.25f * rgb.b;
    return float3(Y, Co, Cg);
}

float3 YCoCgToRGB(float3 ycocg)
{
    float Y = ycocg.x;
    float Co = ycocg.y;
    float Cg = ycocg.z;
    return float3(Y + Co - Cg, Y + Cg, Y - Co - Cg);
}

float4 main(VSOutput input) : SV_Target
{
    float2 uv = input.TexCoord;
    float2 texel = TexelAndParams.xy;
    float3 currHDR = max(0.0f, g_currentHDR.SampleLevel(g_pointClamp, uv, 0).rgb);

    if (FlagsAndPad.x < 0.5f)
    {
        return float4(currHDR, 1.0f);
    }

    // Gather 3x3 neighborhood moments in tone-weighted YCoCg space + frontmost silhouette depth.
    float3 m1 = float3(0.0f, 0.0f, 0.0f);
    float3 m2 = float3(0.0f, 0.0f, 0.0f);
    float closestDepth = 1.0f;
    float2 closestUV = uv;

    [unroll]
    for (int dy = -1; dy <= 1; ++dy)
    {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx)
        {
            float2 sampleUV = saturate(uv + float2(dx, dy) * texel);
            float3 sHDR = max(0.0f, g_currentHDR.SampleLevel(g_pointClamp, sampleUV, 0).rgb);
            float3 sYCoCg = RGBToYCoCg(ToneWeight(sHDR));
            m1 += sYCoCg;
            m2 += sYCoCg * sYCoCg;

            float d = g_depthTex.SampleLevel(g_pointClamp, sampleUV, 0).r;
            if (d < closestDepth)
            {
                closestDepth = d;
                closestUV = sampleUV;
            }
        }
    }

    // Reproject frontmost depth sample into previous frame's UV coordinates.
    float2 ndc = float2(closestUV.x * 2.0f - 1.0f, (1.0f - closestUV.y) * 2.0f - 1.0f);
    float4 worldPos = mul(float4(ndc, closestDepth, 1.0f), InvCurrViewProj);
    worldPos.xyz /= max(abs(worldPos.w), 1e-6f) * (worldPos.w < 0.0f ? -1.0f : 1.0f);

    float4 prevClip = mul(float4(worldPos.xyz, 1.0f), PrevViewProj);
    if (prevClip.w <= 1e-5f)
    {
        return float4(currHDR, 1.0f);
    }

    float2 prevNDC = prevClip.xy / prevClip.w;
    float2 prevUV = float2(prevNDC.x * 0.5f + 0.5f, 0.5f - prevNDC.y * 0.5f);
    if (prevUV.x < 0.0f || prevUV.x > 1.0f || prevUV.y < 0.0f || prevUV.y > 1.0f)
    {
        return float4(currHDR, 1.0f);
    }

    // Variance-clipped AABB in YCoCg space suppresses ghosting on moving characters and wind gusts.
    float3 mean = m1 / 9.0f;
    float3 stddev = sqrt(max(0.0f, (m2 / 9.0f) - mean * mean));
    float gamma = max(0.5f, TexelAndParams.w);
    float3 minBox = mean - gamma * stddev;
    float3 maxBox = mean + gamma * stddev;

    float3 histHDR = max(0.0f, g_historyHDR.SampleLevel(g_linearClamp, prevUV, 0).rgb);
    float3 histYCoCg = clamp(RGBToYCoCg(ToneWeight(histHDR)), minBox, maxBox);
    float3 currYCoCg = RGBToYCoCg(ToneWeight(currHDR));

    // Slightly reduce history retention during fast camera motion to keep silhouettes crisp.
    float2 pixelVelocity = (uv - prevUV) / max(texel, float2(1e-5f, 1e-5f));
    float velPixels = length(pixelVelocity);
    float velDamp = saturate(velPixels / 24.0f);
    float blendWeight = lerp(saturate(TexelAndParams.z), 0.55f, velDamp * 0.65f);

    float3 resolvedTone = YCoCgToRGB(lerp(currYCoCg, histYCoCg, blendWeight));
    float3 resolvedHDR = max(0.0f, InverseToneWeight(resolvedTone));
    return float4(resolvedHDR, 1.0f);
}
