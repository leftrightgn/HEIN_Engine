#include "SkyboxEffect_Common.hlsli"

TextureCube<float4> CubeMap : register(t0);
SamplerState Sampler : register(s0);

float4 main(float3 texCoord : TEXCOORD0) : SV_TARGET0
{
    float3 dir = normalize(texCoord);
    if (SunDirAndMode.w < 0.5f)
    {
        float4 skyColor = CubeMap.Sample(Sampler, dir);
        return float4(skyColor.rgb * SkyTint.rgb * SkyTint.a, skyColor.a);
    }

    float up = dir.y;
    float3 sky = (up >= 0.0f)
        ? lerp(HorizonColor.rgb, ZenithColor.rgb, pow(max(saturate(up), 1e-4f), 0.55f))
        : lerp(HorizonColor.rgb, GroundColor.rgb, pow(max(saturate(-up), 1e-4f), 0.45f));

    // Soft atmospheric scatter halo and crisp solar disc driven by the scene's directional light.
    float3 sunDir = normalize(SunDirAndMode.xyz + float3(0.0f, 1e-5f, 0.0f));
    float sunCos = max(saturate(dot(dir, sunDir)), 1e-4f);
    float halo = pow(sunCos, 16.0f) * 0.28f;
    float disc = smoothstep(0.9992f, 0.9998f, sunCos) * 1.4f;
    float3 sunTint = SunColor.rgb * (halo + disc);

    return float4(sky + sunTint, 1.0f);
}
