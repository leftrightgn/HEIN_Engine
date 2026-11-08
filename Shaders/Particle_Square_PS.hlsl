//--------------------------------------------------------------------------------------
// Particle_Square_PS.hlsl
// Pluggable Pixel Shader: Expanding Shockwave Square
//--------------------------------------------------------------------------------------
#define main HitEffectCombinedMain
#include "Particle_PS.hlsl"
#undef main

float4 main(VSOutput input) : SV_Target
{
    return EvalHaloSquarePS(input);
}
