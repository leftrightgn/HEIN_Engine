//--------------------------------------------------------------------------------------
// Particle_Octagon_PS.hlsl
// Pluggable Pixel Shader: Octagon
//--------------------------------------------------------------------------------------
#define main HitEffectCombinedMain
#include "Particle_PS.hlsl"
#undef main

float4 main(VSOutput input) : SV_Target
{
    return EvalOctagonPS(input);
}
