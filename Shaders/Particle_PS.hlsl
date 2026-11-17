//--------------------------------------------------------------------------------------
// Particle_PS.hlsl
// Pluggable Procedural Pixel Shader for the Stateless GPU Particle System
// Supports procedural Noise-Eroded Droplets/Mist, Velocity Streak Sparks,
// Ethereal Soul/Fire Wisps, and Expanding Shock/Pulse Rings with zero external textures.
//--------------------------------------------------------------------------------------
#include "Particle_Common.hlsli"

Texture2D    NoiseTex           : register(t0);
Texture2D    ProceduralNoiseTex : register(t2);
SamplerState LinearSampler      : register(s0);
SamplerState LinearClampSampler : register(s1);

// Style: Organic Noise-Eroded Droplet & Mist (Blood, Mud, Stone Debris, Poison)
float4 EvalErodedDropletPS(VSOutput input)
{
    float2 uv = input.TexCoord;
    float  r  = length(uv);
    if (r > 1.0f)
    {
        discard;
    }

    float normAge    = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float radialMask = saturate(1.0f - r * r);
    float2 noiseUV = uv * (0.5f * max(ShaderParams.y, 0.2f))
                   + float2(randOffset * 3.17f, randOffset * 5.71f + normAge * 0.45f);
    float noiseVal = NoiseTex.Sample(LinearSampler, noiseUV).r;

    float erosionThreshold = normAge * max(ShaderParams.z, 0.1f) * 0.85f;
    float alpha = smoothstep(erosionThreshold, erosionThreshold + 0.35f, radialMask * (0.42f + 0.58f * noiseVal));
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * (0.65f + 0.50f * (1.0f - r)) * max(ShaderParams.x, 0.2f);
    return float4(rgb, saturate(input.Color.a * alpha));
}

// Style: Anisotropic Incandescent Streak / Spark (Parry Sparks, Sword Clashes, Lightning)
float4 EvalStreakSparkPS(VSOutput input)
{
    float2 uv = input.TexCoord;
    float  r  = length(uv);
    if (r > 1.0f)
    {
        discard;
    }

    float normAge    = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float coreMask = exp(-12.0f * (uv.x * uv.x)) * saturate(1.0f - abs(uv.y));
    float haloMask = saturate(1.0f - r);

    float2 noiseUV = uv * float2(0.5f, 1.5f) * max(ShaderParams.y, 0.2f)
                   + float2(randOffset * 2.1f, -normAge * 2.5f);
    float flicker = 0.72f + 0.28f * NoiseTex.Sample(LinearSampler, noiseUV).r;

    float intensity = (coreMask * 1.45f + haloMask * 0.55f) * (1.0f - normAge * 0.75f) * flicker;
    if (intensity <= 0.01f)
    {
        discard;
    }

    float3 hotWhite = float3(1.0f, 0.98f, 0.92f);
    float3 rgb = lerp(input.Color.rgb, hotWhite, saturate(coreMask * 0.75f)) * max(ShaderParams.x, 0.5f) * intensity;
    return float4(rgb, saturate(input.Color.a * intensity));
}

// Style: Ethereal Swirling Wisp / Flame (Ghost Soul Ectoplasm, Fire Embers, Torch Aura)
float4 EvalSoftWispPS(VSOutput input)
{
    float2 uv = input.TexCoord;
    float  r  = length(uv);
    if (r > 1.0f)
    {
        discard;
    }

    float normAge    = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float angle = (normAge * 2.4f + randOffset * 6.28318f);
    float s = sin(angle);
    float c = cos(angle);
    float2 rotUV = float2(uv.x * c - uv.y * s, uv.x * s + uv.y * c);

    float2 noiseUV = rotUV * (0.45f * max(ShaderParams.y, 0.2f))
                   + float2(randOffset * 4.3f, -normAge * 0.85f);
    float n1 = NoiseTex.Sample(LinearSampler, noiseUV).r;
    float n2 = NoiseTex.Sample(LinearSampler, noiseUV * 2.1f + float2(0.37f, normAge * 0.6f)).r;
    float wispNoise = lerp(n1, n2, 0.45f);

    float softFalloff = pow(saturate(1.0f - r), 1.65f);
    float erode = normAge * max(ShaderParams.z, 0.1f) * 0.65f;
    float alpha = smoothstep(erode, erode + 0.45f, softFalloff * (0.35f + 0.65f * wispNoise));
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 innerGlow = lerp(input.Color.rgb, float3(1.0f, 1.0f, 1.0f), saturate((1.0f - r) * 0.45f));
    float3 rgb = innerGlow * max(ShaderParams.x, 0.2f) * (0.75f + 0.5f * wispNoise);
    return float4(rgb, saturate(input.Color.a * alpha));
}

// Style: Expanding Shock Ring / Pulse Halo (Parry Shockwave, Heavy Slam Ring, Portal Ripple)
void ComputeShapeFrameParams(
    float normAge,
    float minPulseR,
    float maxPulseR,
    float baseWidth,
    float minWidth,
    out float outRadius,
    out float outWidth)
{
    bool lockRadius = (EmitterOrient.z >= 0.5f);
    if (lockRadius)
    {
        outRadius = min(maxPulseR, 0.84f);
        outWidth  = max(minWidth, baseWidth * 0.55f);
    }
    else
    {
        outRadius = lerp(minPulseR, maxPulseR, saturate(normAge * 0.85f + 0.15f));
        outWidth  = max(minWidth, baseWidth * (1.0f - normAge * 0.55f));
    }
}

float4 FinalizeGeometricShapePS(
    VSOutput input,
    float2 uv,
    float hollowDist,
    float solidDist,
    float ringWidth)
{
    float normAge    = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float hollowMask = smoothstep(ringWidth, 0.0f, hollowDist);
    float solidMask  = smoothstep(ringWidth, 0.0f, solidDist);

    float fillFactor = saturate(ShaderParams.z);
    float ringMask   = lerp(hollowMask, solidMask, fillFactor);

    float2 noiseUV = uv * max(ShaderParams.y, 0.2f) + float2(randOffset, normAge * 0.5f);
    float noiseVal = NoiseTex.Sample(LinearSampler, noiseUV).r;

    bool hasExplicitFade = (EmitterOrient.w > 0.001f && EmitterOrient.w < 0.999f);
    bool lockRadius      = (EmitterOrient.z >= 0.5f);
    float ageAlpha       = (1.0f - normAge);
    if (hasExplicitFade)
    {
        // Particle_VS already evaluates ScaleIn -> Plateau -> FadeOut alpha into input.Color.a
        ageAlpha = 1.0f;
    }
    else if (lockRadius)
    {
        ageAlpha = smoothstep(0.0f, 0.10f, normAge) * (1.0f - smoothstep(0.75f, 1.0f, normAge));
    }

    float noiseMod = lockRadius ? (0.78f + 0.22f * noiseVal) : (0.55f + 0.45f * noiseVal);
    float alpha = ringMask * noiseMod * ageAlpha;
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * max(ShaderParams.x, 0.5f) * (1.0f + ringMask * 0.65f);
    return float4(rgb, saturate(input.Color.a * alpha));
}

float4 EvalShockRingPS(VSOutput input)
{
    float2 uv = input.TexCoord;
    float  r  = length(uv);
    if (r > 1.0f)
    {
        discard;
    }

    float ringRadius = 0.0f;
    float ringWidth  = 0.0f;
    ComputeShapeFrameParams(saturate(input.Params.x), 0.24f, 0.84f, 0.20f, 0.05f, ringRadius, ringWidth);
    return FinalizeGeometricShapePS(input, uv, abs(r - ringRadius), r - ringRadius, ringWidth);
}
// Style: Expanding Square (CyberPunk / Tech Pulse)
float4 EvalHaloSquarePS(VSOutput input)
{
    float2 uv    = input.TexCoord;
    float2 absUV = abs(uv);
    float  d     = max(absUV.x, absUV.y);
    if (d > 1.0f)
    {
        discard;
    }

    float squareRadius = 0.0f;
    float ringWidth    = 0.0f;
    ComputeShapeFrameParams(saturate(input.Params.x), 0.25f, 0.88f, 0.22f, 0.06f, squareRadius, ringWidth);
    return FinalizeGeometricShapePS(input, uv, abs(d - squareRadius), d - squareRadius, ringWidth);
}

float EvalSoftWipeMask(float coord01, float prog, float soft)
{
    float threshold = lerp(-soft, 1.0f + soft, prog);
    float mask      = smoothstep(threshold + soft, threshold - soft, coord01);
    mask            = (prog <= 0.0001f) ? 0.0f : mask;
    return (prog >= 0.9999f) ? 1.0f : mask;
}

// Style: Full RGBA Textured Sprite with Image Reveal & UV FX (Custom Texture bound to t0, Noise to t2)
float4 EvalTexturedSpritePS(VSOutput input)
{
    float  normAge    = saturate(input.Params.x);
    float  randOffset = input.Params.y;
    float2 uvQuad     = input.TexCoord;
    float2 baseUV     = float2(uvQuad.x * 0.5f + 0.5f, -uvQuad.y * 0.5f + 0.5f);

    bool   useTileWrap = (abs(ImageUVParams.x - 1.0f) > 0.01f || abs(ImageUVParams.y - 1.0f) > 0.01f ||
                          dot(ImageUVParams.zw, ImageUVParams.zw) > 0.0001f);
    float2 texUV       = baseUV * ImageUVParams.xy + ImageUVParams.zw * normAge;

    int cols = max((int)(ImageFlipParams.x + 0.5f), 1);
    int rows = max((int)(ImageFlipParams.y + 0.5f), 1);
    if (cols * rows > 1)
    {
        float totalFrames = (float)(cols * rows);
        float frameIdx    = floor(fmod(normAge * ImageFlipParams.z * totalFrames, totalFrames));
        float col         = fmod(frameIdx, (float)cols);
        float row         = floor(frameIdx / (float)cols);
        texUV = (frac(texUV) + float2(col, row)) / float2((float)cols, (float)rows);
    }

    float2 noiseUV = baseUV * max(ShaderParams.y, 0.2f) + float2(randOffset * 3.17f, normAge * 0.35f);
    float2 noiseRG = ProceduralNoiseTex.Sample(LinearSampler, noiseUV).rg;
    if (ImageFxParams1.z > 0.0001f)
    {
        texUV += (noiseRG - 0.5f) * ImageFxParams1.z;
    }

    float4 texColor = useTileWrap
        ? NoiseTex.Sample(LinearSampler, texUV)
        : NoiseTex.Sample(LinearClampSampler, texUV);

    bool  useLuma     = (StyleFlags.y > 0.5f);
    bool  reverseWipe = (StyleFlags.z > 0.5f);
    float srcAlpha    = useLuma ? max(texColor.r, max(texColor.g, texColor.b)) : texColor.a;

    int   revealMode = (int)(ImageFxParams0.x + 0.5f);
    float revealMask = 1.0f;
    if (revealMode > 0)
    {
        float prog    = saturate((normAge - ImageFxParams0.y) / max(ImageFxParams0.z - ImageFxParams0.y, 0.001f));
        float soft    = max(ImageFxParams0.w, 0.002f);
        float coord01 = 0.0f;

        if (revealMode == 1 || revealMode == 2)
        {
            float signedX = (revealMode == 1) ? uvQuad.x : -uvQuad.x;
            coord01 = frac(atan2(signedX, uvQuad.y) / 6.2831853f - ImageFxParams1.x + 1.0f);
        }
        else if (revealMode == 3)
        {
            coord01 = abs(atan2(uvQuad.x, uvQuad.y)) / 3.14159265f;
        }
        else if (revealMode == 4)
        {
            coord01 = saturate(length(uvQuad));
        }
        else if (revealMode == 5)
        {
            coord01 = 1.0f - saturate(length(uvQuad));
        }
        else if (revealMode == 6)
        {
            coord01 = baseUV.x;
        }
        else if (revealMode == 7)
        {
            coord01 = 1.0f - baseUV.y;
        }
        else
        {
            coord01 = 1.0f - noiseRG.r;
        }

        revealMask = EvalSoftWipeMask(coord01, prog, soft);
        if (reverseWipe)
        {
            revealMask = 1.0f - revealMask;
        }
    }

    if (ImageFxParams1.y > 0.001f)
    {
        float erode = normAge * ImageFxParams1.y;
        revealMask *= smoothstep(erode, erode + 0.25f, noiseRG.r);
    }

    float alpha = saturate(input.Color.a * srcAlpha * revealMask);
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * texColor.rgb * max(ShaderParams.x, 0.2f);
    return float4(rgb, alpha);
}
// Style: Expanding Shockwave Diamond
float4 EvalDiamondPS(VSOutput input)
{
    float2 uv          = input.TexCoord;
    float2 absUV       = abs(uv);
    float diamondCoord = absUV.x + absUV.y;
    if (diamondCoord > 1.0f)
    {
        discard;
    }

    float diamondRadius = 0.0f;
    float ringWidth     = 0.0f;
    ComputeShapeFrameParams(saturate(input.Params.x), 0.20f, 0.88f, 0.22f, 0.06f, diamondRadius, ringWidth);
    return FinalizeGeometricShapePS(
        input,
        uv,
        abs(diamondCoord - diamondRadius) * 0.70710678f,
        (diamondCoord - diamondRadius) * 0.70710678f,
        ringWidth);
}

// Style: Expanding Octagon (8-Sided Shockwave / Seal)
float4 EvalOctagonPS(VSOutput input)
{
    float2 uv          = input.TexCoord;
    float2 absUV       = abs(uv);
    float octagonCoord = max(max(absUV.x, absUV.y), (absUV.x + absUV.y) * 0.70710678f);
    if (octagonCoord > 1.0f)
    {
        discard;
    }

    float octagonRadius = 0.0f;
    float ringWidth     = 0.0f;
    ComputeShapeFrameParams(saturate(input.Params.x), 0.22f, 0.88f, 0.22f, 0.06f, octagonRadius, ringWidth);
    return FinalizeGeometricShapePS(input, uv, abs(octagonCoord - octagonRadius), octagonCoord - octagonRadius, ringWidth);
}

// Style: 4-Point Parry Star / Hit Spark
float4 EvalFourPointStarPS(VSOutput input)
{
    float2 uv        = input.TexCoord;
    float2 absUV     = abs(uv);
    float  starCoord = sqrt(absUV.x) + sqrt(absUV.y);
    if (starCoord > 1.0f)
    {
        discard;
    }

    float starRadius = 0.0f;
    float ringWidth  = 0.0f;
    ComputeShapeFrameParams(saturate(input.Params.x), 0.22f, 0.88f, 0.22f, 0.06f, starRadius, ringWidth);
    return FinalizeGeometricShapePS(input, uv, abs(starCoord - starRadius), starCoord - starRadius, ringWidth);
}

// Style: Expanding Cross / Plus Sign
float4 EvalCrossPS(VSOutput input)
{
    float2 uv    = input.TexCoord;
    float2 absUV = abs(uv);

    // 3.571428f = 1.0f / 0.28f (makes arm thickness 28% of arm length).
    // Any pixel in the 4 empty corners outside the '+' has crossCoord > 1.0f and discards immediately!
    float crossCoord = max(min(absUV.x, absUV.y) * 3.571428f, max(absUV.x, absUV.y));
    if (crossCoord > 1.0f)
    {
        discard;
    }

    float crossRadius = 0.0f;
    float ringWidth   = 0.0f;
    ComputeShapeFrameParams(saturate(input.Params.x), 0.25f, 0.88f, 0.14f, 0.04f, crossRadius, ringWidth);

    float signedDist = max(min(absUV.x, absUV.y) - crossRadius * 0.28f, max(absUV.x, absUV.y) - crossRadius);
    return FinalizeGeometricShapePS(input, uv, abs(signedDist), signedDist, ringWidth);
}

float EvalPointyHexagonSDF(float2 p, float inRadius)
{
    const float3 k = float3(-0.866025404f, 0.5f, 0.577350269f);
    float2 q = abs(p).yx;
    q -= 2.0f * min(dot(k.xy, q), 0.0f) * k.xy;
    q -= float2(clamp(q.x, -k.z * inRadius, k.z * inRadius), inRadius);
    return length(q) * sign(q.y);
}

float EvalEquilateralTriangleSDF(float2 p, float circumRadius)
{
    const float r = circumRadius * 0.866025404f;
    const float k = 1.732050808f;
    p.x = abs(p.x) - r;
    p.y = p.y + r / k;
    if (p.x + k * p.y > 0.0f)
    {
        p = float2(p.x - k * p.y, -k * p.x - p.y) * 0.5f;
    }
    p.x -= clamp(p.x, -2.0f * r, 0.0f);
    return -length(p) * sign(p.y);
}

// Style: Expanding Hexagon (6-Sided Sci-Fi / Magic Barrier Shield)
float4 EvalHexagonPS(VSOutput input)
{
    float2 uv = input.TexCoord;

    float hexagonRadius = 0.0f;
    float ringWidth     = 0.0f;
    ComputeShapeFrameParams(saturate(input.Params.x), 0.20f, 0.72f, 0.20f, 0.05f, hexagonRadius, ringWidth);
    float sd = EvalPointyHexagonSDF(uv, hexagonRadius);
    if (sd > ringWidth * 1.5f)
    {
        discard;
    }
    return FinalizeGeometricShapePS(input, uv, abs(sd), sd, ringWidth);
}

// Style: Expanding Triangle (3-Sided Rune / Sigil / Warning Pulse)
float4 EvalTrianglePS(VSOutput input)
{
    float2 uv = input.TexCoord;

    float triangleRadius = 0.0f;
    float ringWidth      = 0.0f;
    ComputeShapeFrameParams(saturate(input.Params.x), 0.24f, 0.82f, 0.18f, 0.05f, triangleRadius, ringWidth);
    float sd = EvalEquilateralTriangleSDF(uv, triangleRadius);
    if (sd > ringWidth * 1.5f)
    {
        discard;
    }
    return FinalizeGeometricShapePS(input, uv, abs(sd), sd, ringWidth);
}

float4 main(VSOutput input) : SV_Target
{
    int style = (int)(ShaderParams.w + 0.5f);
    if (style == 1)
    {
        return EvalStreakSparkPS(input);
    }
    else if (style == 2)
    {
        return EvalSoftWispPS(input);
    }
    else if (style == 3)
    {
        return EvalShockRingPS(input);
    }
    else if (style == 4)
    {
        return EvalHaloSquarePS(input); 
    }
    else if (style == 5)
    {
        return EvalTexturedSpritePS(input);
    }
    else if (style == 6)
    {
        return EvalDiamondPS(input);
    }
    else if (style == 7)
    {
        return EvalOctagonPS(input);
    }
    else if (style == 8)
    {
        return EvalFourPointStarPS(input);
    }
    else if (style == 9)
    {
        return EvalCrossPS(input);
    }
    else if (style == 10)
    {
        return EvalHexagonPS(input);
    }
    else if (style == 11)
    {
        return EvalTrianglePS(input);
    }
    return EvalErodedDropletPS(input);
}
