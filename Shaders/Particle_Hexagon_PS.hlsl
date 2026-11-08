//--------------------------------------------------------------------------------------
// Particle_Hexagon_PS.hlsl
// Pluggable Pixel Shader: Hexagon
//--------------------------------------------------------------------------------------
#define main HitEffectCombinedMain
#include "Particle_PS.hlsl"
#undef main

float4 main(VSOutput input) : SV_Target
{
    return EvalHexagonPS(input);
}
