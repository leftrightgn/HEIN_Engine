//--------------------------------------------------------------------------------------
// Particle_Cross_PS.hlsl
// Pluggable Pixel Shader: Cross Effect
//--------------------------------------------------------------------------------------
#define main HitEffectCombinedMain
#include "Particle_PS.hlsl"
#undef main

float4 main(VSOutput input) : SV_Target
{
    return EvalCrossPS(input);
}
