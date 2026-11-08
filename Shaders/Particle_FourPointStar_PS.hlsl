//--------------------------------------------------------------------------------------
// Particle_FourPointStar_PS.hlsl
// Pluggable Pixel Shader: FourPointStar
//--------------------------------------------------------------------------------------
#define main HitEffectCombinedMain
#include "Particle_PS.hlsl"
#undef main

float4 main(VSOutput input) : SV_Target
{
    return EvalFourPointStarPS(input);
}
