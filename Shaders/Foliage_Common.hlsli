//--------------------------------------------------------------------------------------
// Foliage_Common.hlsli
// GPU-Driven Multi-Species Procedural Grass Common Definitions
//--------------------------------------------------------------------------------------

static const float GRASS_TWO_PI = 6.28318530718f;
static const int MAX_GRASS_POINT_LIGHTS = 8;
static const int MAX_GRASS_SPECIES = 4;

// Compact 20-byte per-blade instance layout shared identically between C++, binary storage, CS, and VS.
struct GrassBladeInstance
{
    float3 worldPos;
    uint   packedTransform; // bits 0..11: yaw, 12..19: heightScale, 20..25: widthScale, 26..31: stiffnessLean
    uint   packedSurface;   // bits 0..9: terrainNormal.x, 10..19: terrainNormal.z, 20..29: bladeHash, 30..31: speciesId
};

struct GrassInteractorGPU
{
    float4 posAndRadius;   // xyz: interaction center in world space, w: influence radius
    float4 velAndStrength; // xyz: horizontal velocity push bias, w: bend strength
};

struct GrassPointLightData
{
    float3 Position;
    float  Range;
    float4 ColorAndIntensity; // rgb: color, a: intensity
};

// Per-species procedural blade style profile (0: Meadow, 1: Tall Pampas, 2: Golden Wild, 3: Low Groundcover).
struct GrassSpeciesGPU
{
    float4 rootColorAndHeight; // rgb: root color, a: species height multiplier
    float4 midColorAndWidth;   // rgb: mid color, a: species width multiplier
    float4 tipColorAndBend;    // rgb: tip color, a: species bend/wind multiplier
    float4 accentAndSss;       // rgb: clump accent tint, a: species SSS multiplier
};

// Unpack quantized blade parameters from the 20-byte instance structure.
float UnpackBladeYaw(uint packedTransform)
{
    return (float(packedTransform & 0xFFFu) / 4095.0f) * GRASS_TWO_PI;
}

float UnpackBladeHeightScale(uint packedTransform)
{
    return lerp(0.25f, 3.0f, float((packedTransform >> 12u) & 0xFFu) / 255.0f);
}

float UnpackBladeWidthScale(uint packedTransform)
{
    return lerp(0.40f, 2.0f, float((packedTransform >> 20u) & 0x3Fu) / 63.0f);
}

float UnpackBladeLean(uint packedTransform)
{
    return float((packedTransform >> 26u) & 0x3Fu) / 63.0f;
}

float3 UnpackTerrainNormal(uint packedSurface)
{
    float nx = (float(packedSurface & 0x3FFu) / 1023.0f) * 2.0f - 1.0f;
    float nz = (float((packedSurface >> 10u) & 0x3FFu) / 1023.0f) * 2.0f - 1.0f;
    float ny = sqrt(max(0.0001f, 1.0f - saturate(nx * nx + nz * nz)));
    return normalize(float3(nx, ny, nz));
}

float UnpackBladeHash(uint packedSurface)
{
    return float((packedSurface >> 20u) & 0x3FFu) / 1023.0f;
}

uint UnpackBladeSpecies(uint packedSurface)
{
    return (packedSurface >> 30u) & 0x3u;
}

cbuffer PerFrameBuffer : register(b0)
{
    matrix viewMatrix;
    matrix projectionMatrix;
    matrix lightViewProj;
    float4 cameraPosition;         // xyz: camera world pos, w: elapsed time
    float4 windParams;             // x: windSpeed, y: windStrength, z: noiseScale, w: gustStrength
    float4 windDirAndTerrain;      // xy: normalized windDir, z: terrainWorldWidth, w: terrainWorldHeight
    float4 terrainOriginAndLod;    // x: terrainOriginX, y: lodSwitchDist, z: terrainOriginZ, w: maxRenderDist
    float4 distanceFadeParams;     // x: thinStartDist, y: minFarDensity, z: farWidthBoost, w: clumpScale
    float4 trailOriginAndSize;     // x: trailOriginX, y: trailOriginZ, z: trailWorldSize, w: trailMaxVertDist
    float4 windFieldOriginAndSize; // x: windOriginX, y: windOriginZ, z: windWorldSize, w: useWindFieldFlag
    float4 trailAndViewportParams; // x: viewportHeight, y: trailEnableFlag, z: secondaryTipCurl, w: windTurbulence
};

cbuffer FoliageSettingsBuffer : register(b1)
{
    GrassSpeciesGPU species[MAX_GRASS_SPECIES];
    float4 sssColorAndPower;      // rgb: global subsurface translucency tint, a: global sssStrength
    float4 specularColorAndPower; // rgb: wind-wave sheen color, a: specularStrength
    float4 lightDirection;        // xyz: directional light forward, w: terrainNormalBlend
    float4 lightColor;            // rgb: sun color * intensity, a: aoDarkness
    float4 ambientColor;          // rgb: fallback ambient, a: aoPower
    float4 flags;                 // x: useColorMap, y: colorMapBlend, z: hasShadows, w: clumpStrength
    float4 shapeParams;           // x: effectiveGrassHeight, y: maxGrassWidth, z: restTiltRadians, w: bendCurve
    float4 fogColor;
    float4 fogParams;             // x: fogStart, y: fogEnd, z: shadowDarkness, w: viewThickenStrength
    float4 clumpAndTipParams;     // x: clumpColorStrength, y: farFilterStart, z: farNormalConvergence, w: minPixelWidth
    float4 terrainSplatParams;    // x: hasTex1, y: hasTex2AndAlpha, z: textureTiling, w: splatBlendStrength
    float4 SH_Ar;
    float4 SH_Ag;
    float4 SH_Ab;
    float4 indirectParams;
    int    pointLightCount;
    float3 pointLightPad;
    GrassPointLightData pointLights[MAX_GRASS_POINT_LIGHTS];
};

float3 EvaluateGrassSH2Irradiance(float3 N)
{
    float4 normalSH = float4(N, 1.0f);
    float3 shLight;
    shLight.r = dot(SH_Ar, normalSH);
    shLight.g = dot(SH_Ag, normalSH);
    shLight.b = dot(SH_Ab, normalSH);
    return max(0.0f, shLight);
}

struct GrassVertexInput
{
    // x: side (-1 left, 0 pointed tip, +1 right), y: heightT (0 root -> 1 tip), z: texU (0..1)
    float3 bladeCoord : POSITION;
    uint   instanceId : SV_InstanceID;
};

struct FoliagePixelInput
{
    float4 position     : SV_POSITION;
    float3 normal       : NORMAL;
    float3 worldPos     : TEXCOORD0;
    float4 shadowPos    : TEXCOORD1;
    float4 bladeFactors : TEXCOORD2; // x: heightT, y: clumpColorFactor, z: bladeHash, w: windGustFactor
    float3 tangent      : TEXCOORD3;
    float  viewZ        : TEXCOORD4;
    nointerpolation uint speciesId : BLENDINDICES0;
};
