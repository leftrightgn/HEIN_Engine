//--------------------------------------------------------------------------------------
// PostProcess_Uber_PS.hlsl
// Complete Linear HDR Forward + Screen-Space Depth & Color Grading Uber Shader
// Includes Depth-Reconstructed SSAO, Analytical & Volumetric Raymarched Fog with
// Shadow-Map God Rays, 4-Mip HDR Bloom Composite, CIE/LMS White Balance,
// DaVinci 3-Way Lift/Gamma/Gain Color Wheels, Split Toning, Multi-Curve Tonemapping,
// Contrast-Adaptive Sharpening (CAS), Vignette, Chromatic Aberration, Radial Blur,
// Film Grain, and Interactive Viewport Buffer Visualizer / Split-Screen Comparison.
//--------------------------------------------------------------------------------------

Texture2D              SceneColorTex      : register(t0);
Texture2D<float>       SceneDepthTex      : register(t1);
Texture2D              BloomTex           : register(t2);
Texture2D              ShadowMapTex       : register(t3);
Texture2D              VolumetricFogTex   : register(t4);

SamplerState           LinearClampSampler : register(s0);
SamplerState           PointClampSampler  : register(s1);
SamplerComparisonState ShadowCmpSampler   : register(s2);

cbuffer cbPostProcessUber : register(b0)
{
    matrix InvViewProj;
    matrix ViewMatrix;
    matrix ProjMatrix;
    matrix LightViewProj;

    float3 CameraPos;
    float  Time;

    float2 ViewportSize;
    float2 InvViewportSize;

    float3 LightDir;
    float  NearZ;

    float3 LightColor;
    float  FarZ;

    // Master & Debug View
    int    EnablePostProcess;
    int    TonemapMode;
    int    DebugViewMode;
    float  SplitScreenPosition;

    // SSAO
    int    EnableSSAO;
    float  SSAOIntensity;
    float  SSAORadius;
    float  SSAOBias;

    // Unified Atmospheric & Volumetric Fog
    int    EnableFog;
    int    EnableVolumetricFog;
    float  FogDensity;
    float  FogStartDistance;

    float3 FogColor;
    float  FogMaxDistance;

    float3 FogInscatterColor;
    float  FogBaseHeight;

    float  FogHeightFalloff;
    float  FogAnisotropy;
    float  FogLightShaftIntensity;
    float  FogNoiseAmount;

    float  FogNoiseScale;
    float  FogWindSpeed;
    int    FogRaymarchSteps;
    int    EnableBloom;

    // Bloom
    float3 BloomTint;
    float  BloomIntensity;

    float  BloomThreshold;
    float  BloomSoftKnee;
    float  BloomScatter;
    int    EnableWhiteBalance;

    // White Balance & Global Color Grading
    float  Temperature;
    float  Tint;
    int    EnableColorGrading;
    float  PostExposure;

    float3 ColorFilter;
    float  Contrast;

    float  Saturation;
    float  HueShift;
    int    EnableLiftGammaGain;
    int    EnableSplitToning;

    // 3-Way Color Wheels
    float4 Lift;
    float4 Gamma;
    float4 Gain;

    // Split Toning
    float3 ShadowTint;
    float  SplitBalance;

    float3 HighlightTint;
    int    EnableVignette;

    // Lens & Impact Effects
    float3 VignetteColor;
    float  VignetteIntensity;

    float  VignetteSmoothness;
    int    EnableChromaticAberration;
    float  ChromaticAberration;
    int    EnableRadialBlur;

    float2 RadialBlurCenter;
    float  RadialBlurStrength;
    int    EnableSharpen;

    float  SharpenStrength;
    int    EnableFilmGrain;
    float  FilmGrainIntensity;
    float  Padding0;
};

struct VSOutput
{
    float4 Pos      : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

// Interleaved Gradient Noise (Jimenez 2014) for per-pixel raymarch & SSAO jittering
float InterleavedGradientNoise(float2 pixelPos)
{
    float3 magic = float3(0.06711056f, 0.00583715f, 52.9829189f);
    return frac(magic.z * frac(dot(pixelPos, magic.xy)));
}


float LinearizeDepth(float zNdc)
{
    float denom = max(FarZ - zNdc * (FarZ - NearZ), 0.0001f);
    return (NearZ * FarZ) / denom;
}

float3 ReconstructWorldPos(float2 uv, float zNdc)
{
    float4 clipPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, zNdc, 1.0f);
    float4 worldH  = mul(clipPos, InvViewProj);
    return worldH.xyz / max(worldH.w, 0.00001f);
}

// Depth-Reconstructed Screen-Space Ambient Occlusion (SSAO)
float EvalDepthSSAO(float2 uv, float centerZ, float2 pixelPos)
{
    if (EnableSSAO == 0 || SSAOIntensity <= 0.001f || centerZ >= 0.9998f)
    {
        return 1.0f;
    }

    float centerLinearZ = LinearizeDepth(centerZ);
    if (centerLinearZ > 500.0f)
    {
        return 1.0f;
    }

    float angle = InterleavedGradientNoise(pixelPos) * 6.2831853f;
    float s = sin(angle);
    float c = cos(angle);

    static const float2 kPoissonDisk[8] = {
        float2(-0.7071f,  0.7071f),
        float2(-0.0000f, -0.8750f),
        float2( 0.5303f,  0.5303f),
        float2(-0.6250f, -0.0000f),
        float2( 0.3536f, -0.3536f),
        float2(-0.0000f,  0.3750f),
        float2(-0.1768f, -0.1768f),
        float2( 0.1250f,  0.0000f)
    };

    float2 screenRadius = (SSAORadius * 18.0f / max(centerLinearZ, 2.0f)) * InvViewportSize;
    float occlusion = 0.0f;

    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        float2 dir = float2(
            kPoissonDisk[i].x * c - kPoissonDisk[i].y * s,
            kPoissonDisk[i].x * s + kPoissonDisk[i].y * c
        );
        float2 sampleUV = saturate(uv + dir * screenRadius * (1.0f + 0.25f * i));
        float sampleZ = SceneDepthTex.SampleLevel(PointClampSampler, sampleUV, 0).r;
        float sampleLinearZ = LinearizeDepth(sampleZ);

        float depthDiff = centerLinearZ - sampleLinearZ;
        float rangeCheck = smoothstep(0.0f, 1.0f, (SSAORadius * 8.0f) / max(abs(depthDiff), 0.001f));
        occlusion += (depthDiff > SSAOBias ? 1.0f : 0.0f) * rangeCheck;
    }

    occlusion = (occlusion / 8.0f) * SSAOIntensity;
    float distanceFade = 1.0f - smoothstep(250.0f, 500.0f, centerLinearZ);
    return saturate(1.0f - occlusion * distanceFade);
}

// Henyey-Greenstein Phase Function for Volumetric Forward/Back Light Scattering
float EvalHenyeyGreenstein(float cosTheta, float g)
{
    float g2 = g * g;
    float denom = max(1.0f + g2 - 2.0f * g * cosTheta, 0.001f);
    return (1.0f - g2) / (4.0f * 3.14159265f * pow(denom, 1.5f));
}

// Single-tap analytical exponential height fog when volumetric raymarching is disabled
void EvalAnalyticalHeightFog(
    float2 uv,
    float zNdc,
    out float3 outInscatter,
    out float  outTransmittance)
{
    outInscatter     = float3(0.0f, 0.0f, 0.0f);
    outTransmittance = 1.0f;

    if (EnableFog == 0 || FogDensity <= 0.00001f)
    {
        return;
    }

    float3 worldPos = ReconstructWorldPos(uv, zNdc);
    float3 toPixel  = worldPos - CameraPos;
    float  rayDist  = length(toPixel);
    float  marchLen = max(0.0f, min(rayDist, FogMaxDistance) - min(FogStartDistance, rayDist));

    if (marchLen <= 0.01f)
    {
        return;
    }

    float avgHeight = max(0.0f, ((CameraPos.y + worldPos.y) * 0.5f) - FogBaseHeight);
    float heightAtten = exp(-FogHeightFalloff * avgHeight);
    float opticalDepth = FogDensity * heightAtten * marchLen;
    outTransmittance = exp(-opticalDepth);

    float3 sunDir = normalize(-LightDir);
    float  cosTheta = dot(toPixel / max(rayDist, 0.0001f), sunDir);
    float  phase = EvalHenyeyGreenstein(cosTheta, clamp(FogAnisotropy, -0.88f, 0.88f));

    float3 sunGlow = FogInscatterColor * saturate(phase * FogLightShaftIntensity);
    float3 fogLight = FogColor + sunGlow;
    outInscatter = fogLight * (1.0f - outTransmittance);
}

// Depth-Aware Bilateral Upsample for Half-Resolution Volumetric Fog
float4 SampleVolumetricFogBilateral(float2 uv, float zNdc)
{
    float2 halfResSize = ViewportSize * 0.5f;
    float2 invHalfRes  = InvViewportSize * 2.0f;

    float2 scaledUV  = uv * halfResSize - 0.5f;
    float2 baseCoord = floor(scaledUV);
    float2 f         = frac(scaledUV);

    float linearZ = LinearizeDepth(zNdc);
    float depthThreshold = max(0.4f, linearZ * 0.08f);

    float2 uv00 = (baseCoord + float2(0.5f, 0.5f)) * invHalfRes;
    float2 uv10 = (baseCoord + float2(1.5f, 0.5f)) * invHalfRes;
    float2 uv01 = (baseCoord + float2(0.5f, 1.5f)) * invHalfRes;
    float2 uv11 = (baseCoord + float2(1.5f, 1.5f)) * invHalfRes;

    float d00 = LinearizeDepth(SceneDepthTex.SampleLevel(PointClampSampler, uv00, 0).r);
    float d10 = LinearizeDepth(SceneDepthTex.SampleLevel(PointClampSampler, uv10, 0).r);
    float d01 = LinearizeDepth(SceneDepthTex.SampleLevel(PointClampSampler, uv01, 0).r);
    float d11 = LinearizeDepth(SceneDepthTex.SampleLevel(PointClampSampler, uv11, 0).r);

    float4 c00 = VolumetricFogTex.SampleLevel(PointClampSampler, uv00, 0);
    float4 c10 = VolumetricFogTex.SampleLevel(PointClampSampler, uv10, 0);
    float4 c01 = VolumetricFogTex.SampleLevel(PointClampSampler, uv01, 0);
    float4 c11 = VolumetricFogTex.SampleLevel(PointClampSampler, uv11, 0);

    float sw00 = (1.0f - f.x) * (1.0f - f.y);
    float sw10 = f.x * (1.0f - f.y);
    float sw01 = (1.0f - f.x) * f.y;
    float sw11 = f.x * f.y;

    float dw00 = saturate(1.0f - abs(linearZ - d00) / depthThreshold);
    float dw10 = saturate(1.0f - abs(linearZ - d10) / depthThreshold);
    float dw01 = saturate(1.0f - abs(linearZ - d01) / depthThreshold);
    float dw11 = saturate(1.0f - abs(linearZ - d11) / depthThreshold);

    float w00 = sw00 * dw00;
    float w10 = sw10 * dw10;
    float w01 = sw01 * dw01;
    float w11 = sw11 * dw11;
    float totalW = w00 + w10 + w01 + w11;

    float4 result = c00;
    if (totalW > 0.001f)
    {
        result = (c00 * w00 + c10 * w10 + c01 * w01 + c11 * w11) / totalW;
    }
    else
    {
        float diff00 = abs(linearZ - d00);
        float diff10 = abs(linearZ - d10);
        float diff01 = abs(linearZ - d01);
        float diff11 = abs(linearZ - d11);
        float minDiff = min(min(diff00, diff10), min(diff01, diff11));

        if (minDiff > depthThreshold * 3.0f)
        {
            float3 fallbackScatter = float3(0.0f, 0.0f, 0.0f);
            float  fallbackTrans   = 1.0f;
            EvalAnalyticalHeightFog(uv, zNdc, fallbackScatter, fallbackTrans);
            result = float4(fallbackScatter, fallbackTrans);
        }
        else if (minDiff == diff00)
        {
            result = c00;
        }
        else if (minDiff == diff10)
        {
            result = c10;
        }
        else if (minDiff == diff01)
        {
            result = c01;
        }
        else
        {
            result = c11;
        }
    }

    return result;
}

// CIE / LMS Chromatic Adaptation for White Balance (Temperature & Tint)
float3 ApplyWhiteBalance(float3 color, float temp, float tintVal)
{
    float t1 = temp * (10.0f / 600.0f);
    float t2 = tintVal * (10.0f / 600.0f);

    float x = 0.31271f - t1 * (t1 < 0.0f ? 0.1f : 0.05f);
    float standardY = 2.87f * x - 3.0f * x * x - 0.27509507f;
    float y = standardY + t2 * 0.05f;

    float3 w1 = float3(0.949237f, 1.03542f, 1.08728f);
    float Y = 1.0f;
    float X = Y * x / max(y, 0.0001f);
    float Z = Y * (1.0f - x - y) / max(y, 0.0001f);
    float3 w2 = float3(
        0.7328f * X + 0.4296f * Y - 0.1624f * Z,
        -0.7036f * X + 1.6975f * Y + 0.0061f * Z,
        0.0030f * X + 0.0136f * Y + 0.9834f * Z
    );

    float3 balance = w1 / max(w2, 0.0001f);

    float3 lms = float3(
        0.3811f * color.r + 0.5783f * color.g + 0.0402f * color.b,
        0.1967f * color.r + 0.7244f * color.g + 0.0782f * color.b,
        0.0241f * color.r + 0.1288f * color.g + 0.8444f * color.b
    );
    lms *= balance;

    return max(0.0f, float3(
         4.4679f * lms.x - 3.5873f * lms.y + 0.1193f * lms.z,
        -1.2186f * lms.x + 2.3809f * lms.y - 0.1624f * lms.z,
         0.0497f * lms.x - 0.2439f * lms.y + 1.2045f * lms.z
    ));
}

// Hue Rotation in YIQ Chrominance Space
float3 ApplyHueShift(float3 color, float hueDegrees)
{
    float3 result = color;
    if (abs(hueDegrees) >= 0.01f)
    {
        float rad = hueDegrees * (3.14159265f / 180.0f);
        float c = cos(rad);
        float s = sin(rad);

        float3 yiq = float3(
            dot(color, float3(0.299f,  0.587f,  0.114f)),
            dot(color, float3(0.596f, -0.274f, -0.322f)),
            dot(color, float3(0.211f, -0.523f,  0.312f))
        );

        float iRot = yiq.y * c - yiq.z * s;
        float qRot = yiq.y * s + yiq.z * c;
        yiq.y = iRot;
        yiq.z = qRot;

        result = max(0.0f, float3(
            dot(yiq, float3(1.0f,  0.956f,  0.621f)),
            dot(yiq, float3(1.0f, -0.272f, -0.647f)),
            dot(yiq, float3(1.0f, -1.106f,  1.703f))
        ));
    }
    return result;
}

// DaVinci Resolve / Unreal 3-Way Color Grading Wheels: Lift (Shadows), Gamma (Midtones), Gain (Highlights)
float3 ApplyLiftGammaGain(float3 color, float4 liftVal, float4 gammaVal, float4 gainVal)
{
    float3 liftOffset = liftVal.rgb + liftVal.w;
    float3 gainMult   = max(0.0f, gainVal.rgb + gainVal.w);
    float3 gammaPow   = max(0.05f, gammaVal.rgb + gammaVal.w);

    float3 c = color * gainMult + liftOffset * (1.0f - saturate(color));
    c = max(c, 0.0f);
    return pow(c, 1.0f / gammaPow);
}

// Split Toning (Shadow Tint vs Highlight Tint around Balance Pivot)
float3 ApplySplitToning(float3 color, float3 sTint, float3 hTint, float balance)
{
    float lum = saturate(dot(color, float3(0.2126f, 0.7152f, 0.0722f)) + balance * 0.5f);
    float3 shadows    = lerp(float3(0.5f, 0.5f, 0.5f), sTint, 1.0f - lum);
    float3 highlights = lerp(float3(0.5f, 0.5f, 0.5f), hTint, lum);

    // Soft-light blend
    float3 c = color;
    c = (shadows < 0.5f)
        ? (2.0f * c * shadows + c * c * (1.0f - 2.0f * shadows))
        : (sqrt(max(c, 0.0f)) * (2.0f * shadows - 1.0f) + 2.0f * c * (1.0f - shadows));
    c = (highlights < 0.5f)
        ? (2.0f * c * highlights + c * c * (1.0f - 2.0f * highlights))
        : (sqrt(max(c, 0.0f)) * (2.0f * highlights - 1.0f) + 2.0f * c * (1.0f - highlights));
    return max(c, 0.0f);
}

// Selectable Filmic Tonemapping Curves
float3 TonemapACES(float3 x)
{
    const float a = 2.51f;
    const float b = 0.03f;
    const float c = 2.43f;
    const float d = 0.59f;
    const float e = 0.14f;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float3 TonemapPBRNeutral(float3 color)
{
    const float startCompression = 0.8f - 0.04f;
    const float desaturation = 0.15f;

    float x = min(color.r, min(color.g, color.b));
    float offset = (x < 0.08f) ? (x - 6.25f * x * x) : 0.04f;
    color -= offset;

    float peak = max(color.r, max(color.g, color.b));
    float3 result = saturate(color);
    if (peak >= startCompression)
    {
        const float d = 1.0f - startCompression;
        float newPeak = 1.0f - d * d / (peak + d - startCompression);
        color *= newPeak / max(peak, 0.0001f);

        float g = 1.0f - 1.0f / (desaturation * (peak - newPeak) + 1.0f);
        result = saturate(lerp(color, newPeak.xxx, g));
    }
    return result;
}

float3 HablePartial(float3 x)
{
    float A = 0.15f, B = 0.50f, C = 0.10f, D = 0.20f, E = 0.02f, F = 0.30f;
    return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
}

float3 TonemapFilmicPunchy(float3 color)
{
    float exposureBias = 2.0f;
    float3 curr = HablePartial(color * exposureBias);
    float3 W = HablePartial(11.2f);
    return saturate(curr / max(W, 0.0001f));
}

float3 ApplyTonemapper(float3 hdrColor, int mode)
{
    [branch]
    switch (mode)
    {
        case 0: return TonemapACES(hdrColor);
        case 1: return TonemapPBRNeutral(hdrColor);
        case 2: return TonemapFilmicPunchy(hdrColor);
        case 3: return saturate(hdrColor / (1.0f + hdrColor));
        default: return saturate(hdrColor);
    }
}

// Luminance Heat-Map False Color Visualizer for Exposure Debugging
float3 EvalExposureHeatMap(float lum)
{
    float t = saturate(log2(max(lum, 0.001f) / 0.18f) * 0.2f + 0.5f);
    float3 c0 = float3(0.08f, 0.12f, 0.45f); // Deep underexposed blue
    float3 c1 = float3(0.15f, 0.75f, 0.35f); // Proper mid-gray green
    float3 c2 = float3(0.95f, 0.85f, 0.15f); // Bright highlight yellow
    float3 c3 = float3(0.98f, 0.15f, 0.15f); // Clipped HDR red
    float3 col01 = lerp(c0, c1, saturate(t / 0.33f));
    float3 col12 = lerp(c1, c2, saturate((t - 0.33f) / 0.33f));
    float3 col23 = lerp(c2, c3, saturate((t - 0.66f) / 0.34f));
    return (t < 0.33f) ? col01 : ((t < 0.66f) ? col12 : col23);
}

float4 main(VSOutput input) : SV_TARGET
{
    float2 uv       = input.TexCoord;
    float2 pixelPos = input.Pos.xy;

    // Sample Raw Scene HDR & Hardware Depth
    float3 rawSceneHDR = SceneColorTex.SampleLevel(LinearClampSampler, uv, 0).rgb;
    float  zNdc        = SceneDepthTex.SampleLevel(PointClampSampler, uv, 0).r;

    // Fast-path early returns for raw buffers to avoid executing entire post-processing pipeline
    [branch]
    if (DebugViewMode == 1) // Raw Scene HDR (Clamped)
    {
        return float4(saturate(rawSceneHDR), 1.0f);
    }
    [branch]
    if (DebugViewMode == 2) // Linear Depth
    {
        float linD = saturate(LinearizeDepth(zNdc) / max(FogMaxDistance, 100.0f));
        return float4(linD.xxx, 1.0f);
    }

    [branch]
    if (EnablePostProcess == 0)
    {
        return float4(saturate(rawSceneHDR), 1.0f);
    }

    // Sample Scene Color with optional Chromatic Aberration & Radial Impact Blur
    float3 workingHDR = rawSceneHDR;

    [branch]
    if (EnableChromaticAberration != 0 && ChromaticAberration > 0.0001f)
    {
        float2 centerOffset = uv - float2(0.5f, 0.5f);
        float2 caOffset = centerOffset * ChromaticAberration;
        workingHDR.r = SceneColorTex.SampleLevel(LinearClampSampler, saturate(uv + caOffset), 0).r;
        workingHDR.g = rawSceneHDR.g;
        workingHDR.b = SceneColorTex.SampleLevel(LinearClampSampler, saturate(uv - caOffset), 0).b;
    }

    [branch]
    if (EnableRadialBlur != 0 && RadialBlurStrength > 0.0001f)
    {
        float2 blurVec = (RadialBlurCenter - uv) * RadialBlurStrength;
        float3 blurAccum = workingHDR;
        [unroll]
        for (int s = 1; s <= 6; ++s)
        {
            blurAccum += SceneColorTex.SampleLevel(LinearClampSampler, saturate(uv + blurVec * (s / 6.0f)), 0).rgb;
        }
        workingHDR = blurAccum / 7.0f;
    }

    // Contrast-Adaptive Sharpening (CAS 4-Tap Neighbor Filter)
    [branch]
    if (EnableSharpen != 0 && SharpenStrength > 0.001f)
    {
        float3 n = SceneColorTex.SampleLevel(LinearClampSampler, uv + float2(0.0f, -InvViewportSize.y), 0).rgb;
        float3 s = SceneColorTex.SampleLevel(LinearClampSampler, uv + float2(0.0f,  InvViewportSize.y), 0).rgb;
        float3 w = SceneColorTex.SampleLevel(LinearClampSampler, uv + float2(-InvViewportSize.x, 0.0f), 0).rgb;
        float3 e = SceneColorTex.SampleLevel(LinearClampSampler, uv + float2( InvViewportSize.x, 0.0f), 0).rgb;
        float3 neighborAvg = (n + s + w + e) * 0.25f;
        workingHDR = max(0.0f, workingHDR + (workingHDR - neighborAvg) * (SharpenStrength * 1.25f));
    }

    // Evaluate Depth-Reconstructed SSAO
    float ssaoMask = EvalDepthSSAO(uv, zNdc, pixelPos);
    workingHDR *= ssaoMask;

    // Atmospheric Fog & Pre-Integrated Volumetric Fog
    float3 fogInscatter     = float3(0.0f, 0.0f, 0.0f);
    float  fogTransmittance = 1.0f;
    [branch]
    if (EnableFog != 0)
    {
        [branch]
        if (EnableVolumetricFog != 0)
        {
            float4 fogSample = SampleVolumetricFogBilateral(uv, zNdc);
            fogInscatter = fogSample.rgb;
            fogTransmittance = fogSample.a;
        }
        else
        {
            EvalAnalyticalHeightFog(uv, zNdc, fogInscatter, fogTransmittance);
        }
    }
    workingHDR = workingHDR * fogTransmittance + fogInscatter;
    // Composite Dual-Filter 4-Mip HDR Bloom
    float3 bloomContribution = float3(0.0f, 0.0f, 0.0f);
    [branch]
    if (EnableBloom != 0 && BloomIntensity > 0.0001f)
    {
        bloomContribution = BloomTex.SampleLevel(LinearClampSampler, uv, 0).rgb * BloomTint * BloomIntensity;
        workingHDR += bloomContribution;
    }

    // White Balance (Temperature & Tint)
    [branch]
    if (EnableWhiteBalance != 0 && (abs(Temperature) > 0.01f || abs(Tint) > 0.01f))
    {
        workingHDR = ApplyWhiteBalance(workingHDR, Temperature, Tint);
    }

    // Global Color Adjustments (Exposure, Color Filter, Contrast, Hue Shift, Saturation)
    [branch]
    if (EnableColorGrading != 0)
    {
        workingHDR *= exp2(PostExposure);
        workingHDR *= ColorFilter;

        // Contrast around mid-gray 0.18
        workingHDR = max(0.0f, (workingHDR - 0.18f) * Contrast + 0.18f);

        // Hue Shift
        workingHDR = ApplyHueShift(workingHDR, HueShift);

        // Saturation
        float lum = dot(workingHDR, float3(0.2126f, 0.7152f, 0.0722f));
        workingHDR = max(0.0f, lerp(lum.xxx, workingHDR, Saturation));
    }

    // DaVinci 3-Way Color Grading Wheels (Lift / Gamma / Gain)
    [branch]
    if (EnableLiftGammaGain != 0)
    {
        workingHDR = ApplyLiftGammaGain(workingHDR, Lift, Gamma, Gain);
    }

    // Split Toning
    [branch]
    if (EnableSplitToning != 0)
    {
        workingHDR = ApplySplitToning(workingHDR, ShadowTint, HighlightTint, SplitBalance);
    }

    // Selectable Tonemapping Curve (HDR -> LDR [0..1])
    float3 gradedLDR = ApplyTonemapper(workingHDR, TonemapMode);

    // Vignette
    [branch]
    if (EnableVignette != 0 && VignetteIntensity > 0.001f)
    {
        float2 centered = (uv - float2(0.5f, 0.5f)) * float2(ViewportSize.x / max(ViewportSize.y, 1.0f), 1.0f);
        float dist = length(centered) * 1.4142f;
        float vig = smoothstep(1.0f, max(0.01f, 1.0f - VignetteSmoothness), dist * (0.5f + VignetteIntensity));
        gradedLDR = lerp(VignetteColor, gradedLDR, vig);
    }

    // Cinematic Film Grain
    [branch]
    if (EnableFilmGrain != 0 && FilmGrainIntensity > 0.0001f)
    {
        float grain = InterleavedGradientNoise(pixelPos + frac(Time * 60.0f) * 100.0f) * 2.0f - 1.0f;
        gradedLDR = saturate(gradedLDR + grain * FilmGrainIntensity * (1.0f - gradedLDR * 0.5f));
    }

    // ------------------------------------------------------------------
    // VIEWPORT BUFFER VISUALIZATION & INTERACTIVE SPLIT-SCREEN WIPE
    // ------------------------------------------------------------------
    [branch]
    if (DebugViewMode == 3) // SSAO Contact Occlusion Mask
    {
        return float4(ssaoMask.xxx, 1.0f);
    }
    else if (DebugViewMode == 4) // Atmospheric / Volumetric Fog & God Rays Only
    {
        return float4(TonemapACES(fogInscatter + (1.0f - fogTransmittance) * 0.15f), 1.0f);
    }
    else if (DebugViewMode == 5) // Bloom Bright-Pass Extract
    {
        return float4(TonemapACES(bloomContribution * 2.0f), 1.0f);
    }
    else if (DebugViewMode == 6) // Luminance / Exposure Heat-Map
    {
        float sceneLum = dot(workingHDR, float3(0.2126f, 0.7152f, 0.0722f));
        return float4(EvalExposureHeatMap(sceneLum), 1.0f);
    }
    else if (DebugViewMode == 7) // Split-Screen Wipe (Left: Raw Scene, Right: Full Post-Processed)
    {
        float distToLine = abs(uv.x - SplitScreenPosition) * ViewportSize.x;
        if (distToLine < 1.5f)
        {
            return float4(0.25f, 0.85f, 1.0f, 1.0f); // Crisp cyan split line
        }
        float3 outCol = (uv.x < SplitScreenPosition) ? saturate(rawSceneHDR) : gradedLDR;
        return float4(outCol, 1.0f);
    }

    return float4(gradedLDR, 1.0f);
}
