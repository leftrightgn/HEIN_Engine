// PostProcess_VolumetricFog_PS.hlsl
// Half-Resolution Pre-Integrated Volumetric Fog & Shadow-Map God Rays
// Downsamples raymarching workload by 75% while preserving continuous atmospheric scattering

cbuffer CB_PostProcessUber : register(b0)
{
    float4x4 InvViewProj;
    float4x4 ViewMatrix;
    float4x4 ProjMatrix;
    float4x4 LightViewProj;

    float3   CameraPos;
    float    Time;

    float2   ViewportSize;
    float2   InvViewportSize;

    float3   LightDir;
    float    NearZ;

    float3   LightColor;
    float    FarZ;

    // Master & Debug View
    int      EnablePostProcess;
    int      TonemapMode;
    int      DebugViewMode;
    float    SplitScreenPosition;

    // SSAO
    int      EnableSSAO;
    float    SSAOIntensity;
    float    SSAORadius;
    float    SSAOBias;

    // Unified Atmospheric & Volumetric Fog
    int      EnableFog;
    int      EnableVolumetricFog;
    float    FogDensity;
    float    FogStartDistance;

    float3   FogColor;
    float    FogMaxDistance;

    float3   FogInscatterColor;
    float    FogBaseHeight;

    float    FogHeightFalloff;
    float    FogAnisotropy;
    float    FogLightShaftIntensity;
    float    FogNoiseAmount;

    float    FogNoiseScale;
    float    FogWindSpeed;
    int      FogRaymarchSteps;
    float    Padding0;
};

Texture2D   SceneDepthTex      : register(t0);
Texture2D   ShadowMapTex       : register(t1);

SamplerState            LinearClampSampler : register(s0);
SamplerState            PointClampSampler  : register(s1);
SamplerComparisonState  ShadowCmpSampler   : register(s2);

struct VSOutput
{
    float4 Pos      : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

float InterleavedGradientNoise(float2 screenPos)
{
    float3 magic = float3(0.06711056f, 0.00583715f, 52.9829189f);
    return frac(magic.z * frac(dot(screenPos, magic.xy)));
}

float Hash31(float3 p3)
{
    p3 = frac(p3 * 0.1031f);
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.x + p3.y) * p3.z);
}

float EvalNoise3D(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0f - 2.0f * f);

    float n000 = Hash31(i + float3(0, 0, 0));
    float n100 = Hash31(i + float3(1, 0, 0));
    float n010 = Hash31(i + float3(0, 1, 0));
    float n110 = Hash31(i + float3(1, 1, 0));
    float n001 = Hash31(i + float3(0, 0, 1));
    float n101 = Hash31(i + float3(1, 0, 1));
    float n011 = Hash31(i + float3(0, 1, 1));
    float n111 = Hash31(i + float3(1, 1, 1));

    float nx00 = lerp(n000, n100, f.x);
    float nx10 = lerp(n010, n110, f.x);
    float nx01 = lerp(n001, n101, f.x);
    float nx11 = lerp(n011, n111, f.x);

    float nxy0 = lerp(nx00, nx10, f.y);
    float nxy1 = lerp(nx01, nx11, f.y);

    return lerp(nxy0, nxy1, f.z);
}

float3 ReconstructWorldPos(float2 uv, float zNdc)
{
    float4 clipPos = float4(uv.x * 2.0f - 1.0f, (1.0f - uv.y) * 2.0f - 1.0f, zNdc, 1.0f);
    float4 worldH  = mul(clipPos, InvViewProj);
    return worldH.xyz / max(worldH.w, 0.00001f);
}

float EvalHenyeyGreenstein(float cosTheta, float g)
{
    float g2 = g * g;
    float denom = max(1.0f + g2 - 2.0f * g * cosTheta, 0.001f);
    return (1.0f - g2) / (4.0f * 3.14159265f * pow(denom, 1.5f));
}

float SampleShadowVisibilityAtWorldPos(float3 worldPos, float3 cameraPos, float maxShadowDist)
{
    float camDist = length(worldPos - cameraPos);
    float shadowDistFade = 1.0f - smoothstep(maxShadowDist * 0.70f, maxShadowDist, camDist);
    float4 lightClip = mul(float4(worldPos, 1.0f), LightViewProj);
    float3 projCoords = lightClip.xyz / max(lightClip.w, 0.0001f);
    float2 shadowUV = float2(projCoords.x * 0.5f + 0.5f, -projCoords.y * 0.5f + 0.5f);

    float result = 0.0f;
    if (shadowUV.x >= 0.0f && shadowUV.x <= 1.0f && shadowUV.y >= 0.0f && shadowUV.y <= 1.0f && projCoords.z >= 0.0f && projCoords.z <= 1.0f)
    {
        float sampled = ShadowMapTex.SampleCmpLevelZero(ShadowCmpSampler, shadowUV, projCoords.z - 0.0015f).r;
        float edgeDistX = min(shadowUV.x, 1.0f - shadowUV.x);
        float edgeDistY = min(shadowUV.y, 1.0f - shadowUV.y);
        float edgeDistZ = min(projCoords.z, 1.0f - projCoords.z);
        float minEdge = min(min(edgeDistX, edgeDistY), edgeDistZ);
        float fadeMarginUV = 0.10f;
        float edgeFactor = saturate(minEdge / fadeMarginUV);
        result = lerp(0.0f, sampled, edgeFactor) * shadowDistFade;
    }

    return result;
}

float4 main(VSOutput input) : SV_TARGET
{
    int2   halfCoord = int2(input.Pos.xy);
    int2   fullCoord = halfCoord * 2;
    float2 uv        = (float2(fullCoord) + 0.5f) * InvViewportSize;
    float2 pixelPos  = input.Pos.xy;

    if (EnableFog == 0 || FogDensity <= 0.00001f)
    {
        return float4(0.0f, 0.0f, 0.0f, 1.0f);
    }

    // Deterministic integer texel load from full-res depth buffer (avoids 2x2 crack rounding)
    float  zNdc     = SceneDepthTex.Load(int3(fullCoord, 0)).r;
    float3 worldPos = ReconstructWorldPos(uv, zNdc);
    float3 toPixel  = worldPos - CameraPos;
    float  rayDist  = length(toPixel);
    float3 rayDir   = toPixel / max(rayDist, 0.0001f);

    // Concentrate volumetric shadow raymarching within the near/mid-field shadow range;
    // distant fog beyond volumetricMaxDist is integrated analytically in the tail pass.
    float volumetricMaxDist = min(FogMaxDistance, 110.0f);

    float marchEndDist = min(rayDist, volumetricMaxDist);
    float marchStartDist = min(FogStartDistance, marchEndDist);
    float totalMarchLen = max(0.0f, marchEndDist - marchStartDist);

    if (totalMarchLen <= 0.01f)
    {
        return float4(0.0f, 0.0f, 0.0f, 1.0f);
    }

    float3 sunDir = normalize(-LightDir);
    float cosTheta = dot(rayDir, sunDir);
    // Cap forward Henyey-Greenstein spike
    float phase = min(EvalHenyeyGreenstein(cosTheta, clamp(FogAnisotropy, -0.85f, 0.85f)), 3.5f);

    if (EnableVolumetricFog == 0)
    {
        float avgHeight = max(0.0f, ((CameraPos.y + worldPos.y) * 0.5f) - FogBaseHeight);
        float heightAtten = exp(-FogHeightFalloff * avgHeight);
        float opticalDepth = FogDensity * heightAtten * totalMarchLen;
        float transmittance = exp(-opticalDepth);

        float3 sunGlow = FogInscatterColor * saturate(phase * FogLightShaftIntensity);
        float3 fogLight = FogColor + sunGlow;
        float3 inscatter = fogLight * (1.0f - transmittance);
        return float4(inscatter, saturate(transmittance));
    }

    int steps = clamp(FogRaymarchSteps, 12, 24);
    float invSteps = 1.0f / (float)steps;
    // Use 70% step-interval jitter to dissolve discrete raymarch slicing behind thin pillars
    float jitter = 0.5f + (InterleavedGradientNoise(pixelPos) - 0.5f) * 0.70f;

    float  transmittance = 1.0f;
    float3 accumScatter  = float3(0.0f, 0.0f, 0.0f);
    float3 windOffset    = float3(Time * FogWindSpeed, Time * FogWindSpeed * 0.22f, -Time * FogWindSpeed * 0.65f);

    [loop]
    for (int i = 0; i < steps; ++i)
    {
        float normStep = ((float)i + jitter) * invSteps;
        float normStepNext = ((float)i + 1.0f + jitter) * invSteps;
        float curveCurr = lerp(normStep, normStep * normStep, 0.35f);
        float curveNext = min(lerp(normStepNext, normStepNext * normStepNext, 0.35f), 1.0f);
        float t = marchStartDist + totalMarchLen * curveCurr;
        float tNext = marchStartDist + totalMarchLen * curveNext;
        float stepSize = max(tNext - t, 0.05f);

        float3 samplePos = CameraPos + rayDir * t;

        float heightAboveBase = max(0.0f, samplePos.y - FogBaseHeight);
        float localDensity = FogDensity * exp(-FogHeightFalloff * heightAboveBase);

        if (localDensity <= 0.00001f)
        {
            continue;
        }

        if (FogNoiseAmount > 0.001f)
        {
            float n = EvalNoise3D(samplePos * FogNoiseScale + windOffset);
            localDensity *= lerp(1.0f, n * 1.65f, saturate(FogNoiseAmount));
        }

        float shadowVis = SampleShadowVisibilityAtWorldPos(samplePos, CameraPos, 110.0f);
        // Ramp shaft scattering over near distance so thin foreground air does not wash out dark silhouettes
        float shaftDistRamp = smoothstep(3.5f, 20.0f, t);
        float3 godRayLight = FogInscatterColor * LightColor * (shadowVis * phase * FogLightShaftIntensity * shaftDistRamp);
        float3 stepLight = FogColor + godRayLight;

        float stepTransmittance = exp(-localDensity * stepSize);
        accumScatter += transmittance * (1.0f - stepTransmittance) * stepLight;
        transmittance *= stepTransmittance;

        if (transmittance < 0.01f)
        {
            break;
        }
    }

    if (rayDist > volumetricMaxDist && FogMaxDistance > volumetricMaxDist)
    {
        float tailEndDist = min(rayDist, FogMaxDistance);
        float tailLen = max(0.0f, tailEndDist - volumetricMaxDist);
        float avgHeight = max(0.0f, ((CameraPos.y + worldPos.y) * 0.5f) - FogBaseHeight);
        float tailDensity = FogDensity * exp(-FogHeightFalloff * avgHeight);
        float tailTransmittance = exp(-tailDensity * tailLen);

        float3 tailSunGlow = FogInscatterColor * LightColor * saturate(phase * FogLightShaftIntensity * 0.35f);
        float3 tailLight = FogColor + tailSunGlow;
        accumScatter += transmittance * (1.0f - tailTransmittance) * tailLight;
        transmittance *= tailTransmittance;
    }

    return float4(accumScatter, saturate(transmittance));
}
