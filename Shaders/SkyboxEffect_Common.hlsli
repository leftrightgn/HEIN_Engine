#ifndef __SKYBOXEFFECT_COMMON_HLSLI__
#define __SKYBOXEFFECT_COMMON_HLSLI__

cbuffer SkyboxConstants : register(b0)
{
    float4x4 WorldViewProj;
    float4   SkyTint;       // (r, g, b, multiplier)
    float4   ZenithColor;   // Overhead sky dome color in procedural mode
    float4   HorizonColor;  // Horizon band color in procedural mode
    float4   GroundColor;   // Lower hemisphere color below the horizon
    float4   SunColor;      // Directional sun disc and scatter halo color
    float4   SunDirAndMode; // xyz = direction toward sun, w >= 0.5 selects procedural sky
};

struct VSOutput
{
    float3 TexCoord : TEXCOORD0;
    float4 PositionPS : SV_Position;
};

#endif
