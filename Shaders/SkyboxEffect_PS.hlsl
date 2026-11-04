#include "SkyboxEffect_Common.hlsli"

TextureCube<float4> CubeMap : register(t0);
SamplerState Sampler : register(s0);

float4 main(float3 texCoord : TEXCOORD0) : SV_TARGET0
{
    float4 skyColor = CubeMap.Sample(Sampler, normalize(texCoord));
    return float4(skyColor.rgb * SkyTint.rgb * SkyTint.a, skyColor.a);
}