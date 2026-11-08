//--------------------------------------------------------------------------------------
// Particle_Diamond_PS.hlsl
// Pluggable Pixel Shader: Expanding Shockwave Diamond
//--------------------------------------------------------------------------------------
#define main HitEffectCombinedMain
#include "Particle_PS.hlsl"
#undef main

float4 main(VSOutput input) : SV_Target
{
    return EvalDiamondPS(input);
}
