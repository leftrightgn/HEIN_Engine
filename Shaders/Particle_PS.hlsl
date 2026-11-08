//--------------------------------------------------------------------------------------
// Particle_PS.hlsl
// Pluggable Procedural Pixel Shader for the Stateless GPU Particle System
// Supports procedural Noise-Eroded Droplets/Mist, Velocity Streak Sparks,
// Ethereal Soul/Fire Wisps, and Expanding Shock/Pulse Rings with zero external textures.
//--------------------------------------------------------------------------------------
#include "Particle_Common.hlsli"

Texture2D    NoiseTex      : register(t0);
SamplerState LinearSampler : register(s0);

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
float4 EvalShockRingPS(VSOutput input)
{
    float2 uv = input.TexCoord;
    float  r  = length(uv);
    if (r > 1.0f)
    {
        discard;
    }

    float normAge    = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float ringRadius = lerp(0.25f, 0.88f, saturate(normAge * 0.85f + 0.15f));
    float ringWidth  = max(0.06f, 0.22f * (1.0f - normAge * 0.55f));

    // Continuous transition from hollow outer ring to solid filled circle:
    float hollowDist = abs(r - ringRadius);
    float hollowMask = smoothstep(ringWidth, 0.0f, hollowDist);
    float solidDist  = r - ringRadius;
    float solidMask  = smoothstep(ringWidth, 0.0f, solidDist);

    float fillFactor = saturate(ShaderParams.z);
    float ringMask   = lerp(hollowMask, solidMask, fillFactor);

    float2 noiseUV = uv * max(ShaderParams.y, 0.2f) + float2(randOffset, normAge * 0.5f);
    float noiseVal = NoiseTex.Sample(LinearSampler, noiseUV).r;

    float alpha = ringMask * (0.55f + 0.45f * noiseVal) * (1.0f - normAge);
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * max(ShaderParams.x, 0.5f) * (1.0f + ringMask * 0.65f);
    return float4(rgb, saturate(input.Color.a * alpha));
}

// Style: Expanding Square (CyberPunk / Tech Pulse)
float4 EvalHaloSquarePS(VSOutput input)
{
    float2 uv = input.TexCoord;
    float2 absUV = abs(uv);
    if (max(absUV.x, absUV.y) > 1.0f)
    {
        discard;
    }

    float normAge    = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float squareRadius = lerp(0.25f, 0.88f, saturate(normAge * 0.85f + 0.15f));
    float ringWidth    = max(0.06f, 0.22f * (1.0f - normAge * 0.55f));
    float d            = max(absUV.x, absUV.y);

    // Continuous transition from hollow outer square to solid filled square:
    float hollowDist = abs(d - squareRadius);
    float hollowMask = smoothstep(ringWidth, 0.0f, hollowDist);
    float solidDist  = d - squareRadius;
    float solidMask  = smoothstep(ringWidth, 0.0f, solidDist);

    float fillFactor = saturate(ShaderParams.z);
    float ringMask   = lerp(hollowMask, solidMask, fillFactor);

    float2 noiseUV = uv * max(ShaderParams.y, 0.2f) + float2(randOffset, normAge * 0.5f);
    float noiseVal = NoiseTex.Sample(LinearSampler, noiseUV).r;

    float alpha = ringMask * (0.55f + 0.45f * noiseVal) * (1.0f - normAge);
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * max(ShaderParams.x, 0.5f) * (1.0f + ringMask * 0.65f);
    return float4(rgb, saturate(input.Color.a * alpha));
}

// Style: Full RGBA Textured Sprite (Custom Texture bound to t0)
float4 EvalTexturedSpritePS(VSOutput input)
{
    float2 texUV    = float2(input.TexCoord.x * 0.5f + 0.5f, -input.TexCoord.y * 0.5f + 0.5f);
    float4 texColor = NoiseTex.Sample(LinearSampler, texUV);
    float alpha     = saturate(input.Color.a * texColor.a);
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

    float normAge    = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float diamondRadius = lerp(0.20f, 0.88f, saturate(normAge * 0.85f + 0.15f));
    float ringWidth     = max(0.06f, 0.22f * (1.0f - normAge * 0.55f));

    // True perpendicular Euclidean distance to the expanding diamond perimeter:
    float hollowDist = abs(diamondCoord - diamondRadius) * 0.70710678f;
    float hollowMask = smoothstep(ringWidth, 0.0f, hollowDist);
    float solidDist  = (diamondCoord - diamondRadius) * 0.70710678f;
    float solidMask  = smoothstep(ringWidth, 0.0f, solidDist);

    float fillFactor = saturate(ShaderParams.z);
    float ringMask   = lerp(hollowMask, solidMask, fillFactor);

    float2 noiseUV = uv * max(ShaderParams.y, 0.2f) + float2(randOffset, normAge * 0.5f);
    float noiseVal = NoiseTex.Sample(LinearSampler, noiseUV).r;

    float alpha = ringMask * (0.55f + 0.45f * noiseVal) * (1.0f - normAge);
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * max(ShaderParams.x, 0.5f) * (1.0f + ringMask * 0.65f);
    return float4(rgb, saturate(input.Color.a * alpha));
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

    float normAge    = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float octagonRadius = lerp(0.22f, 0.88f, saturate(normAge * 0.85f + 0.15f));
    float ringWidth     = max(0.06f, 0.22f * (1.0f - normAge * 0.55f));


    float hollowDist = abs(octagonCoord - octagonRadius);
    float hollowMask = smoothstep(ringWidth, 0.0f, hollowDist);
    float solidDist  = octagonCoord - octagonRadius;
    float solidMask  = smoothstep(ringWidth, 0.0f, solidDist);

    float fillFactor = saturate(ShaderParams.z);
    float ringMask   = lerp(hollowMask, solidMask, fillFactor);

    float2 noiseUV = uv * max(ShaderParams.y, 0.2f) + float2(randOffset, normAge * 0.5f);
    float noiseVal = NoiseTex.Sample(LinearSampler, noiseUV).r;

    float alpha = ringMask * (0.55f + 0.45f * noiseVal) * (1.0f - normAge);
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * max(ShaderParams.x, 0.5f) * (1.0f + ringMask * 0.65f);
    return float4(rgb, saturate(input.Color.a * alpha));
}

// Style: 4-Point Parry Star / Hit Spark
float4 EvalFourPointStarPS(VSOutput input)
{
    float2 uv = input.TexCoord;
    float2 absUV = abs(uv);
    float starCoord = sqrt(absUV.x) + sqrt(absUV.y);
    if (starCoord > 1.0f)
    {
        discard;
    }
    
    float normAge = saturate(input.Params.x);
    float randOffset = input.Params.y;
    
    float starRadius = lerp(0.22f, 0.88f, saturate(normAge * 0.85f + 0.15f));
    float ringWidth = max(0.06f, 0.22f * (1.0f - normAge * 0.55f));

    float hollowDist = abs(starCoord - starRadius);
    float hollowMask = smoothstep(ringWidth, 0.0f, hollowDist);
    float solidDist = starCoord - starRadius;
    float solidMask = smoothstep(ringWidth, 0.0f, solidDist);

    float fillFactor = saturate(ShaderParams.z);
    float ringMask = lerp(hollowMask, solidMask, fillFactor);

    float2 noiseUV = uv * max(ShaderParams.y, 0.2f) + float2(randOffset, normAge * 0.5f);
    float noiseVal = NoiseTex.Sample(LinearSampler, noiseUV).r;

    float alpha = ringMask * (0.55f + 0.45f * noiseVal) * (1.0f - normAge);
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * max(ShaderParams.x, 0.5f) * (1.0f + ringMask * 0.65f);
    return float4(rgb, saturate(input.Color.a * alpha));
}

// Style: Expanding Cross / Plus Sign
float4 EvalCrossPS(VSOutput input)
{
    float2 uv = input.TexCoord;
    float2 absUV = abs(uv);

    // 3.571428f = 1.0f / 0.28f (makes arm thickness 28% of arm length).
    // Any pixel in the 4 empty corners outside the '+' has crossCoord > 1.0f and discards immediately!
    float crossCoord = max(min(absUV.x, absUV.y) * 3.571428f, max(absUV.x, absUV.y));
    if (crossCoord > 1.0f)
    {
        discard;
    }

    float normAge = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float crossRadius = lerp(0.25f, 0.88f, saturate(normAge * 0.85f + 0.15f));
    float ringWidth = max(0.04f, 0.14f * (1.0f - normAge * 0.55f));

    // True 1:1 distance so the side walls and end caps have equal outline thickness:
    float signedDist = max(min(absUV.x, absUV.y) - crossRadius * 0.28f, max(absUV.x, absUV.y) - crossRadius);
    float hollowDist = abs(signedDist);
    float hollowMask = smoothstep(ringWidth, 0.0f, hollowDist);
    float solidMask = smoothstep(ringWidth, 0.0f, signedDist);

    float fillFactor = saturate(ShaderParams.z);
    float ringMask = lerp(hollowMask, solidMask, fillFactor);

    float2 noiseUV = uv * max(ShaderParams.y, 0.2f) + float2(randOffset, normAge * 0.5f);
    float noiseVal = NoiseTex.Sample(LinearSampler, noiseUV).r;

    float alpha = ringMask * (0.55f + 0.45f * noiseVal) * (1.0f - normAge);
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * max(ShaderParams.x, 0.5f) * (1.0f + ringMask * 0.65f);
    return float4(rgb, saturate(input.Color.a * alpha));
}

// Style: Expanding Hexagon (6-Sided Sci-Fi / Magic Barrier Shield)
float4 EvalHexagonPS(VSOutput input)
{
    float2 uv          = input.TexCoord;
    float2 absUV       = abs(uv);
    float hexagonCoord = max(absUV.x, absUV.x * 0.50f + absUV.y * 0.8660254f);
    if (hexagonCoord > 1.0f)
    {
        discard;
    }

    float normAge    = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float hexagonRadius = lerp(0.22f, 0.88f, saturate(normAge * 0.85f + 0.15f));
    float ringWidth     = max(0.06f, 0.22f * (1.0f - normAge * 0.55f));

    float hollowDist = abs(hexagonCoord - hexagonRadius);
    float hollowMask = smoothstep(ringWidth, 0.0f, hollowDist);
    float solidDist  = hexagonCoord - hexagonRadius;
    float solidMask  = smoothstep(ringWidth, 0.0f, solidDist);

    float fillFactor = saturate(ShaderParams.z);
    float ringMask   = lerp(hollowMask, solidMask, fillFactor);

    float2 noiseUV = uv * max(ShaderParams.y, 0.2f) + float2(randOffset, normAge * 0.5f);
    float noiseVal = NoiseTex.Sample(LinearSampler, noiseUV).r;

    float alpha = ringMask * (0.55f + 0.45f * noiseVal) * (1.0f - normAge);
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * max(ShaderParams.x, 0.5f) * (1.0f + ringMask * 0.65f);
    return float4(rgb, saturate(input.Color.a * alpha));
}

// Style: Expanding Triangle (3-Sided Rune / Sigil / Warning Pulse)
float4 EvalTrianglePS(VSOutput input)
{
    float2 uv = input.TexCoord;
    float absX = abs(uv.x);

    // 1 flat bottom wall (-uv.y) + 2 angled 60-degree top walls = 3 equal sides!
    float triangleCoord = max(-uv.y, absX * 0.8660254f + uv.y * 0.5f);
    if (triangleCoord > 1.0f)
    {
        discard;
    }

    float normAge = saturate(input.Params.x);
    float randOffset = input.Params.y;

    float triangleRadius = lerp(0.18f, 0.65f, saturate(normAge * 0.85f + 0.15f));
    float ringWidth = max(0.05f, 0.18f * (1.0f - normAge * 0.55f));

    // Continuous transition from hollow outer triangle to solid filled triangle:
    float hollowDist = abs(triangleCoord - triangleRadius);
    float hollowMask = smoothstep(ringWidth, 0.0f, hollowDist);
    float solidDist = triangleCoord - triangleRadius;
    float solidMask = smoothstep(ringWidth, 0.0f, solidDist);

    float fillFactor = saturate(ShaderParams.z);
    float ringMask = lerp(hollowMask, solidMask, fillFactor);

    float2 noiseUV = uv * max(ShaderParams.y, 0.2f) + float2(randOffset, normAge * 0.5f);
    float noiseVal = NoiseTex.Sample(LinearSampler, noiseUV).r;

    float alpha = ringMask * (0.55f + 0.45f * noiseVal) * (1.0f - normAge);
    if (alpha <= 0.01f)
    {
        discard;
    }

    float3 rgb = input.Color.rgb * max(ShaderParams.x, 0.5f) * (1.0f + ringMask * 0.65f);
    return float4(rgb, saturate(input.Color.a * alpha));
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
