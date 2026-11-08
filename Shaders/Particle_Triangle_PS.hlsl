//--------------------------------------------------------------------------------------
// Particle_Triangle_PS.hlsl
// Pluggable Pixel Shader: Expanding Triangle (3-Sided Rune / Sigil / Warning Pulse)
//--------------------------------------------------------------------------------------
#define main HitEffectCombinedMain
#include "Particle_PS.hlsl"
#undef main

float4 main(VSOutput input) : SV_Target
{
    return EvalTrianglePS(input);
}
